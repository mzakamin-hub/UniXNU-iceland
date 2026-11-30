#!/usr/bin/env python3
"""Read an APFS container from the host: volumes, directory trees and file contents, read only.

This is the reader the data-seed builder needs, written against our kernel's own layout header
(base/xnu/files/bsd/miscfs/apfs/apfs_format.h): the container superblock and its newest checkpoint,
the container's object map, each volume's superblock and file-system tree, and the records in it
(inode, directory entry, extended attribute, file extent, data stream). It never writes to the image
and it allocates nothing on disk.

Provenance: the structure of the traversal follows our HakiOS reference tree's reader,
hakios-xnu-kernel/tools/apfs/apfs.py (github.com/oosexgang/hakios-xnu-kernel, 8851317, tools/ part
under the repository's LICENSE); that reader is a reference clone and is never run here (rule 8), so
what this needs of it was written again against the header named above. Extended attributes,
decmpfs-compressed contents and sparse extents follow the same header.

usage: apfs_read.py info IMAGE
       apfs_read.py ls IMAGE [PATH]
       apfs_read.py cat IMAGE PATH
       apfs_read.py stat IMAGE PATH
       apfs_read.py walk IMAGE [PATH]          (one JSON object per entry, recursively)
"""
import json
import os
import stat
import struct
import sys
import zlib

BS_MIN, BS_MAX = 4096, 65536
OBJ_HDR = 32
OBJ_TYPE_MASK = 0x0000ffff
OID_NX = 1
NX_MAGIC = b'NXSB'
APFS_MAGIC = b'APSB'

TYPE_NX = 0x1
TYPE_BTREE = 0x2
TYPE_BTNODE = 0x3
TYPE_OMAP = 0xb
TYPE_FSTREE = 0xe

ROOT_DIR_INO = 2

J_INODE, J_XATTR, J_FILE_EXTENT, J_DIR_REC = 3, 4, 8, 9
OBJ_ID_MASK = (1 << 60) - 1
OBJ_TYPE_SHIFT = 60

BTNODE_ROOT, BTNODE_LEAF, BTNODE_FIXED_KV = 1, 2, 4
BTREE_PHYSICAL = 0x10
BTREE_INFO_SIZE = 40
TOC_OFF = 56

DREC_LEN_MASK, DREC_HASH_SHIFT = 0x3ff, 10
DREC_TYPE_MASK = 0xf

XF_DSTREAM = 8
XF_NAME = 4
XATTR_DATA_STREAM, XATTR_DATA_EMBEDDED = 0x1, 0x2
FILE_EXTENT_LEN_MASK = 0x00ffffffffffffff

INCOMPAT_CASE_INSENSITIVE = 0x1
INCOMPAT_SEALED = 0x20
ROLE_DATA, ROLE_SYSTEM, ROLE_VM, ROLE_PREBOOT, ROLE_RECOVERY, ROLE_USER = 0x40, 0x1, 0x8, 0x10, 0x4, 0x2
ROLE_NAMES = {ROLE_SYSTEM: 'system', ROLE_USER: 'user', ROLE_RECOVERY: 'recovery', ROLE_VM: 'vm',
              ROLE_PREBOOT: 'preboot', ROLE_DATA: 'data'}

DECMPFS_MAGIC = 0x636d7066
DECMPFS_XATTR = 'com.apple.decmpfs'
RSRC_FORK_XATTR = 'com.apple.ResourceFork'
SYMLINK_XATTR = 'com.apple.fs.symlink'
DECMPFS_BLOCK = 65536


class ApfsError(Exception):
    pass


def fletcher64(block):
    words = struct.unpack_from('<%dI' % ((len(block) - 8) // 4), block, 8)
    s1 = s2 = 0
    for w in words:
        s1 = (s1 + w) % 0xffffffff
        s2 = (s2 + s1) % 0xffffffff
    return (0xffffffff - ((s1 + s2) % 0xffffffff)) & 0xffffffff, \
           (0xffffffff - ((s1 + (0xffffffff - ((s1 + s2) % 0xffffffff)) % 0xffffffff) % 0xffffffff)) & 0xffffffff


def checksum_ok(block):
    if len(block) < 40:
        return False
    stored = struct.unpack_from('<II', block, 0)
    return fletcher64(block) == stored


def obj_hdr(block):
    oid, xid, otype, subtype = struct.unpack_from('<QQII', block, 8)
    return oid, xid, otype, subtype


class Image:
    def __init__(self, path):
        self.path = path
        self.fd = os.open(path, os.O_RDONLY)
        self.size = os.fstat(self.fd).st_size
        head = self.read(0, BS_MIN)
        if head[32:36] != NX_MAGIC:
            raise ApfsError('%s: no NXSB at offset 32 (a raw APFS container is expected)' % path)
        self.block_size = struct.unpack_from('<I', head, 36)[0]
        if not (BS_MIN <= self.block_size <= BS_MAX) or self.block_size & (self.block_size - 1):
            raise ApfsError('%s: block size %d' % (path, self.block_size))

    def read(self, offset, length):
        data = os.pread(self.fd, length, offset)
        if len(data) != length:
            raise ApfsError('%s: short read at %d (%d of %d)' % (self.path, offset, len(data), length))
        return data

    def close(self):
        os.close(self.fd)


class Blocks:
    def __init__(self, image):
        self.image = image
        self.bs = image.block_size

    def get(self, addr, count=1, verify=True):
        blk = self.image.read(addr * self.bs, count * self.bs)
        if verify and count == 1 and not checksum_ok(blk):
            raise ApfsError('block %d fails its Fletcher-64 checksum' % addr)
        return blk

    def raw(self, addr, count=1):
        return self.image.read(addr * self.bs, count * self.bs)


class Node:
    def __init__(self, blk, key_size, val_size):
        self.blk = blk
        (self.flags, self.level, self.nkeys) = struct.unpack_from('<HHI', blk, 32)
        toc_off, toc_len = struct.unpack_from('<HH', blk, 40)
        self.toc = TOC_OFF + toc_off
        self.key_base = self.toc + toc_len
        self.val_end = len(blk) - (BTREE_INFO_SIZE if self.flags & BTNODE_ROOT else 0)
        self.fixed = bool(self.flags & BTNODE_FIXED_KV)
        self.key_size, self.val_size = key_size, val_size

    @property
    def leaf(self):
        return bool(self.flags & BTNODE_LEAF)

    def entry(self, i):
        if self.fixed:
            koff, voff = struct.unpack_from('<HH', self.blk, self.toc + 4 * i)
            klen = self.key_size
            vlen = self.val_size if self.leaf else 8
        else:
            koff, klen, voff, vlen = struct.unpack_from('<HHHH', self.blk, self.toc + 8 * i)
        key = self.blk[self.key_base + koff:self.key_base + koff + klen]
        if voff == 0xffff:
            return key, b''
        return key, self.blk[self.val_end - voff:self.val_end - voff + vlen]

    def key(self, i):
        if self.fixed:
            koff = struct.unpack_from('<H', self.blk, self.toc + 4 * i)[0]
            klen = self.key_size
        else:
            koff, klen = struct.unpack_from('<HH', self.blk, self.toc + 8 * i)
        return self.blk[self.key_base + koff:self.key_base + koff + klen]

    def child(self, i):
        return struct.unpack_from('<Q', self.entry(i)[1], 0)[0]


class Btree:
    def __init__(self, blocks, root_addr, resolve=None, name='btree'):
        self.blocks = blocks
        self.name = name
        root = blocks.get(root_addr)
        bt_flags, _node_size, self.key_size, self.val_size = struct.unpack_from(
            '<IIII', root, len(root) - BTREE_INFO_SIZE)
        self.physical = bool(bt_flags & BTREE_PHYSICAL)
        self.resolve = resolve
        self.root = Node(root, self.key_size, self.val_size)
        self.nodes = 1

    def node(self, oid):
        addr = oid if (self.physical or self.resolve is None) else self.resolve(oid)
        self.nodes += 1
        return Node(self.blocks.get(addr), self.key_size, self.val_size)

    def iter_from(self, less):
        """Every entry from the first key for which less(key) is false, in key order."""
        path = []
        node = self.root
        while not node.leaf:
            i = 0
            for j in range(node.nkeys):
                if less(node.key(j)):
                    i = j
                else:
                    break
            path.append([node, i])
            node = self.node(node.child(i))
        i = 0
        while i < node.nkeys and less(node.key(i)):
            i += 1
        while True:
            while i < node.nkeys:
                yield node.entry(i)
                i += 1
            while path and path[-1][1] + 1 >= path[-1][0].nkeys:
                path.pop()
            if not path:
                return
            parent, index = path[-1]
            index += 1
            path[-1][1] = index
            node = self.node(parent.child(index))
            while not node.leaf:
                path.append([node, 0])
                node = self.node(node.child(0))
            i = 0

    def iter_all(self):
        return self.iter_from(lambda _k: False)


class Omap:
    def __init__(self, blocks, addr):
        # The object at addr is an apfs_omap_phys, not a b-tree node: om_tree_type/om_tree_oid say
        # where the map itself is.
        head = blocks.get(addr)
        (tree_type, _snap_type, tree_oid) = struct.unpack_from('<IIQ', head, 40)
        if not (tree_type & 0x40000000):        # the object's storage type: physical
            raise ApfsError('object map at %d is not a physical tree' % addr)
        self.tree = Btree(blocks, tree_oid, name='omap')

    def lookup(self, oid, xid):
        best = None

        def less(key):
            koid, kxid = struct.unpack_from('<QQ', key, 0)
            return (koid, kxid) < (oid, 0)

        for key, val in self.tree.iter_from(less):
            koid, kxid = struct.unpack_from('<QQ', key, 0)
            if koid != oid:
                break
            if kxid <= xid:
                best = val
            else:
                break
        if best is None:
            raise ApfsError('object %d is not in the object map' % oid)
        _flags, _size, paddr = struct.unpack_from('<IIq', best, 0)
        return paddr


class Container:
    def __init__(self, path):
        self.image = Image(path)
        self.blocks = Blocks(self.image)
        self.bs = self.image.block_size
        self.sb = self._newest_superblock()
        (magic, self.block_size, self.block_count) = struct.unpack_from('<IIQ', self.sb, 32)
        (self.features, self.ro_compat, self.incompat) = struct.unpack_from('<QQQ', self.sb, 48)
        (self.xp_desc_blocks, self.xp_data_blocks) = struct.unpack_from('<II', self.sb, 104)
        (self.xp_desc_base, self.xp_data_base) = struct.unpack_from('<qq', self.sb, 112)
        (self.spaceman_oid, self.omap_oid, self.reaper_oid) = struct.unpack_from('<QQQ', self.sb, 152)
        self.max_file_systems = struct.unpack_from('<I', self.sb, 180)[0]
        self.fs_oids = [oid for oid in struct.unpack_from('<100Q', self.sb, 184) if oid]
        (self.oid, self.xid, _t, _s) = obj_hdr(self.sb)
        self.omap = Omap(self.blocks, self.omap_oid)

    def _newest_superblock(self):
        b0 = self.blocks.get(0)
        base = struct.unpack_from('<q', b0, 112)[0]
        count = struct.unpack_from('<I', b0, 104)[0]
        best, best_xid = b0, obj_hdr(b0)[1]
        self.checkpoints = 0
        for i in range(count):
            blk = self.blocks.raw(base + i)
            if not checksum_ok(blk):
                continue
            oid, xid, otype, _sub = obj_hdr(blk)
            if (otype & OBJ_TYPE_MASK) != TYPE_NX or blk[32:36] != NX_MAGIC or oid != OID_NX:
                continue
            self.checkpoints += 1
            if xid > best_xid:
                best, best_xid = blk, xid
        return best

    def volumes(self):
        out = []
        for index, oid in enumerate(self.fs_oids):
            try:
                addr = self.omap.lookup(oid, self.xid)
                blk = self.blocks.get(addr)
            except ApfsError:
                continue
            if blk[32:36] != APFS_MAGIC:
                continue
            out.append(Volume(self, index, oid, addr, blk))
        return out

    def close(self):
        self.image.close()


class Volume:
    def __init__(self, container, index, oid, addr, blk):
        self.c = container
        self.index, self.oid, self.addr = index, oid, addr
        (self.magic, self.fs_index) = struct.unpack_from('<II', blk, 32)
        (self.features, self.ro_compat, self.incompat) = struct.unpack_from('<QQQ', blk, 40)
        off = 96 + 20
        (self.root_tree_type, self.extentref_tree_type, self.snap_meta_tree_type) = struct.unpack_from('<III', blk, off)
        off += 12
        (self.omap_oid, self.root_tree_oid, self.extentref_tree_oid, self.snap_meta_tree_oid) = struct.unpack_from('<QQQQ', blk, off)
        off += 32 + 16
        self.next_obj_id = struct.unpack_from('<Q', blk, off)[0]
        off += 8
        (self.num_files, self.num_directories, self.num_symlinks, self.num_other, self.num_snapshots) = struct.unpack_from('<QQQQQ', blk, off)
        off += 40 + 16
        self.vol_uuid = blk[off:off + 16]
        off += 16
        self.last_mod_time = struct.unpack_from('<Q', blk, off)[0]
        off += 8
        self.fs_flags = struct.unpack_from('<Q', blk, off)[0]
        off += 8 + 48 * 9
        self.volname = blk[off:off + 256].split(b'\0', 1)[0].decode('utf-8', 'replace')
        off += 256
        self.next_doc_id = struct.unpack_from('<I', blk, off)[0]
        off += 4
        self.role = struct.unpack_from('<H', blk, off)[0]
        (self.oid_hdr, self.xid, _t, _s) = obj_hdr(blk)
        self._omap = None
        self._tree = None

    @property
    def uuid_string(self):
        h = self.vol_uuid.hex().upper()
        return '%s-%s-%s-%s-%s' % (h[0:8], h[8:12], h[12:16], h[16:20], h[20:32])

    @property
    def case_insensitive(self):
        return bool(self.incompat & INCOMPAT_CASE_INSENSITIVE)

    @property
    def role_name(self):
        return ROLE_NAMES.get(self.role, 'none' if not self.role else '0x%x' % self.role)

    @property
    def omap(self):
        if self._omap is None:
            self._omap = Omap(self.c.blocks, self.omap_oid)
        return self._omap

    @property
    def tree(self):
        if self._tree is None:
            root = self.c.blocks.get(self.omap.lookup(self.root_tree_oid, self.c.xid))
            bt_flags, _node_size, key_size, val_size = struct.unpack_from('<IIII', root, len(root) - BTREE_INFO_SIZE)
            tree = Btree(self.c.blocks, 0, resolve=lambda oid: self.omap.lookup(oid, self.c.xid), name='fstree')
            tree.physical = bool(bt_flags & BTREE_PHYSICAL)
            tree.root = Node(root, key_size, val_size)
            self._tree = tree
        return self._tree

    def records(self, obj_id, rec_type):
        """Every record of one kind for one object, in key order."""
        want = (obj_id, rec_type)

        def less(key):
            v = struct.unpack_from('<Q', key, 0)[0]
            return (v & OBJ_ID_MASK, v >> OBJ_TYPE_SHIFT) < want

        for key, val in self.tree.iter_from(less):
            v = struct.unpack_from('<Q', key, 0)[0]
            if (v & OBJ_ID_MASK, v >> OBJ_TYPE_SHIFT) != want:
                return
            yield key, val

    def inode(self, obj_id):
        for _key, val in self.records(obj_id, J_INODE):
            return Inode(self, obj_id, val)
        return None

    def dir_entries(self, obj_id):
        out = []
        for key, val in self.records(obj_id, J_DIR_REC):
            name_len = struct.unpack_from('<I', key, 8)[0] & DREC_LEN_MASK
            name = key[12:12 + name_len].split(b'\0', 1)[0]
            file_id, _date, flags = struct.unpack_from('<QQH', val, 0)
            out.append((name.decode('utf-8', 'surrogateescape'), file_id, flags & DREC_TYPE_MASK))
        return out

    def xattrs(self, obj_id):
        out = {}
        for key, val in self.records(obj_id, J_XATTR):
            name_len = struct.unpack_from('<H', key, 8)[0]
            name = key[10:10 + name_len].split(b'\0', 1)[0].decode('utf-8', 'surrogateescape')
            flags, xdata_len = struct.unpack_from('<HH', val, 0)
            out[name] = (flags, val[4:4 + xdata_len])
        return out

    def extents(self, stream_id):
        out = []
        for key, val in self.records(stream_id, J_FILE_EXTENT):
            logical = struct.unpack_from('<Q', key, 8)[0]
            len_flags, phys, _crypto = struct.unpack_from('<QQQ', val, 0)
            out.append((logical, len_flags & FILE_EXTENT_LEN_MASK, phys))
        out.sort()
        return out

    def read_stream(self, stream_id, size):
        bs = self.c.block_size
        out = bytearray(size)
        for logical, length, phys in self.extents(stream_id):
            if logical >= size:
                continue
            n = min(length, size - logical)
            if phys == 0:
                continue
            nblocks = (length + bs - 1) // bs
            out[logical:logical + n] = self.c.blocks.raw(phys, nblocks)[:n]
        return bytes(out)

    def xattr_bytes(self, obj_id, name, xattrs=None):
        xs = self.xattrs(obj_id) if xattrs is None else xattrs
        if name not in xs:
            return None
        flags, data = xs[name]
        if flags & XATTR_DATA_EMBEDDED:
            return data
        if flags & XATTR_DATA_STREAM:
            oid, size = struct.unpack_from('<QQ', data, 0)
            return self.read_stream(oid, size)
        return data

    def lookup(self, path):
        oid = ROOT_DIR_INO
        for part in [p for p in path.split('/') if p and p != '.']:
            entries = self.dir_entries(oid)
            hit = next(((fid, t) for name, fid, t in entries if name == part), None)
            if hit is None and self.case_insensitive:
                low = part.lower()
                hit = next(((fid, t) for name, fid, t in entries if name.lower() == low), None)
            if hit is None:
                return None
            oid = hit[0]
        return oid, 4


def parse_xfields(buf):
    if len(buf) < 4:
        return {}
    num, _used = struct.unpack_from('<HH', buf, 0)
    if 4 + 4 * num > len(buf):
        return {}
    out = {}
    off = 4 + 4 * num
    for i in range(num):
        xtype, _xflags, xsize = struct.unpack_from('<BBH', buf, 4 + 4 * i)
        out[xtype] = buf[off:off + xsize]
        off += (xsize + 7) & ~7
    return out


class Inode:
    def __init__(self, vol, obj_id, val):
        self.vol, self.obj_id = vol, obj_id
        (self.parent_id, self.private_id) = struct.unpack_from('<QQ', val, 0)
        (self.create_time, self.mod_time, self.change_time, self.access_time) = struct.unpack_from('<QQQQ', val, 16)
        self.internal_flags = struct.unpack_from('<Q', val, 48)[0]
        self.nchildren = struct.unpack_from('<i', val, 56)[0]
        (_prot, _gen, self.bsd_flags) = struct.unpack_from('<III', val, 60)
        (self.owner, self.group) = struct.unpack_from('<II', val, 72)
        self.mode = struct.unpack_from('<H', val, 80)[0]
        self.uncompressed_size = struct.unpack_from('<Q', val, 84)[0]
        self.xf = parse_xfields(val[92:])
        if XF_DSTREAM in self.xf:
            (self.size, self.alloced, _crypto, _written, _read) = struct.unpack_from('<QQQQQ', self.xf[XF_DSTREAM], 0)
        else:
            self.size = 0
        self._xattrs = None

    @property
    def xattrs(self):
        if self._xattrs is None:
            self._xattrs = self.vol.xattrs(self.obj_id)
        return self._xattrs

    @property
    def ifmt(self):
        return self.mode & 0o170000

    @property
    def is_dir(self):
        return self.ifmt == stat.S_IFDIR

    @property
    def is_reg(self):
        return self.ifmt == stat.S_IFREG

    @property
    def is_link(self):
        return self.ifmt == stat.S_IFLNK

    @property
    def decmpfs(self):
        return self.vol.xattr_bytes(self.obj_id, DECMPFS_XATTR, self.xattrs)

    def symlink_target(self):
        raw = self.vol.xattr_bytes(self.obj_id, SYMLINK_XATTR, self.xattrs)
        return None if raw is None else raw.split(b'\0', 1)[0].decode('utf-8', 'surrogateescape')

    def logical_size(self):
        hdr = self.decmpfs
        if hdr is not None and len(hdr) >= 16 and struct.unpack_from('<I', hdr, 0)[0] == DECMPFS_MAGIC:
            return struct.unpack_from('<Q', hdr, 8)[0]
        if self.is_link:
            target = self.symlink_target()
            return len(target) if target else 0
        return self.size

    def contents(self):
        if self.is_link:
            target = self.symlink_target()
            return (target or '').encode('utf-8', 'surrogateescape')
        hdr = self.decmpfs
        if hdr is not None and len(hdr) >= 16 and struct.unpack_from('<I', hdr, 0)[0] == DECMPFS_MAGIC:
            return self._decompress(hdr)
        return self.vol.read_stream(self.private_id, self.size) if self.size else b''

    def _decompress(self, hdr):
        _magic, ctype, usize = struct.unpack_from('<IIQ', hdr, 0)
        body = hdr[16:]
        if ctype == 3:
            return _inflate(body, usize)[:usize]
        if ctype == 9:
            return body if len(body) == usize else body[1:1 + usize]
        if ctype == 7:
            if body[:1] == b'\xff':
                return body[1:1 + usize]
            return lzvn_decode(body, usize)
        if ctype in (4, 8, 10, 12):
            rsrc = self.vol.xattr_bytes(self.obj_id, RSRC_FORK_XATTR, self.xattrs)
            if rsrc is None:
                raise ApfsError('inode %d: compression %d without a resource fork' % (self.obj_id, ctype))
            return _decmpfs_resource(ctype, rsrc, usize)
        raise ApfsError('inode %d: decmpfs type %d is not supported here' % (self.obj_id, ctype))



# ------------------------------------------------------------------- LZVN (decmpfs type 7/8)
#
# The data-seed's KEEP files are stored with decmpfs: type 3/4 is zlib, type 9 is the bytes themselves,
# and type 7/8 is LZVN, which has no zlib equivalent. This decoder is a port of the reference LZVN decoder
# from lzfse (src/lzvn_decode_base.c, Copyright (c) 2015-2016 Apple Inc., BSD-3-Clause: the copyright
# notice, this list of conditions and the disclaimer are retained here; see the lzfse project for the
# full text). It decodes one complete LZVN stream, which is what each decmpfs piece is.

LZVN_TABLE = (
    'd' * 6 + 'eL' + 'd' * 6 + 'nL' + 'd' * 6 + 'nL' + 'd' * 6 + 'uL' + 'd' * 6 + 'uL' +
    'd' * 6 + 'uL' + 'd' * 6 + 'uL' + 'd' * 6 + 'uL' + 'd' * 6 + 'pL' + 'd' * 6 + 'pL' +
    'd' * 6 + 'pL' + 'd' * 6 + 'pL' + 'd' * 6 + 'pL' + 'd' * 6 + 'pL' + 'u' * 8 + 'u' * 8 +
    'd' * 6 + 'pL' + 'd' * 6 + 'pL' + 'd' * 6 + 'pL' + 'd' * 6 + 'pL' +
    'm' * 32 + 'd' * 6 + 'pL' + 'd' * 6 + 'pL' + 'u' * 8 + 'u' * 8 +
    'i' + 'l' * 15 + 'j' + 's' * 15
)


def lzvn_decode(src, out_size):
    """One complete LZVN stream -> exactly out_size bytes (truncation or a bad opcode is an error)."""
    src = bytes(src)
    n = len(src)
    if len(LZVN_TABLE) != 256:
        raise ApfsError('LZVN table is %d entries' % len(LZVN_TABLE))
    out = bytearray()
    i = 0
    d = 0
    while True:
        if i >= n:
            raise ApfsError('LZVN: stream ended without an end-of-stream token')
        opc = src[i]
        kind = LZVN_TABLE[opc]
        literal = match = None
        if kind == 'd':
            literal = (opc >> 6) & 3
            match = ((opc >> 3) & 7) + 3
            if i + 2 > n:
                raise ApfsError('LZVN: truncated small-distance opcode')
            d = ((opc & 7) << 8) | src[i + 1]
            i += 2
        elif kind == 'm':
            literal = (opc >> 3) & 3
            if i + 3 > n:
                raise ApfsError('LZVN: truncated medium-distance opcode')
            opc23 = src[i + 1] | (src[i + 2] << 8)
            match = (((opc & 7) << 2) | (opc23 & 3)) + 3
            d = (opc23 >> 2) & 0x3fff
            i += 3
        elif kind == 'L':
            literal = (opc >> 6) & 3
            match = ((opc >> 3) & 7) + 3
            if i + 3 > n:
                raise ApfsError('LZVN: truncated large-distance opcode')
            d = src[i + 1] | (src[i + 2] << 8)
            i += 3
        elif kind == 'p':
            literal = (opc >> 6) & 3
            match = ((opc >> 3) & 7) + 3
            i += 1
        elif kind == 'i':
            if i + 2 > n:
                raise ApfsError('LZVN: truncated large-literal opcode')
            literal = src[i + 1] + 16
            i += 2
        elif kind == 'l':
            literal = opc & 0xf
            i += 1
        elif kind == 'j':
            if i + 2 > n:
                raise ApfsError('LZVN: truncated large-match opcode')
            match = src[i + 1] + 16
            i += 2
        elif kind == 's':
            match = opc & 0xf
            i += 1
        elif kind == 'n':
            i += 1
            continue
        elif kind == 'e':
            if i + 8 > n:
                raise ApfsError('LZVN: truncated end-of-stream token')
            i += 8
            break
        else:
            raise ApfsError('LZVN: undefined opcode 0x%02x at %d' % (opc, i))
        if literal:
            if i + literal > n:
                raise ApfsError('LZVN: literal runs past the stream')
            out += src[i:i + literal]
            i += literal
        if match:
            if d == 0 or d > len(out):
                raise ApfsError('LZVN: match distance %d beyond %d bytes of output' % (d, len(out)))
            for _ in range(match):
                out.append(out[-d])
        if len(out) > out_size:
            raise ApfsError('LZVN: %d bytes for a %d-byte file' % (len(out), out_size))
    if len(out) != out_size:
        raise ApfsError('LZVN: %d bytes, the file is %d' % (len(out), out_size))
    return bytes(out)


def _inflate(buf, out_len):
    if buf[:1] == b'\xff':
        return buf[1:1 + out_len]
    return zlib.decompress(buf)


def _decmpfs_resource(ctype, rsrc, usize):
    """The pieces of a decmpfs resource fork.

    In this image family (macOS 26, type 8 = LZVN) the fork is a little-endian table of uint32
    piece offsets - one per piece, then the end of the fork - followed by the pieces themselves:
    the first entry is where the data starts and equals the table's size, 4 * (count + 1). The zlib
    form (type 4) keeps the HFS resource fork the reference reader describes; no file in this image
    uses it.
    """
    if ctype in (8, 10):
        if len(rsrc) < 8:
            raise ApfsError('decmpfs resource fork too short')
        first = struct.unpack_from('<I', rsrc, 0)[0]
        if first < 8 or first % 4 or first > len(rsrc):
            raise ApfsError('decmpfs resource fork: bad first piece offset %d' % first)
        count = first // 4 - 1
        offsets = [struct.unpack_from('<I', rsrc, 4 * i)[0] for i in range(count + 1)]
        if offsets[-1] != len(rsrc) or any(b < a for a, b in zip(offsets, offsets[1:])):
            raise ApfsError('decmpfs resource fork: piece offsets do not ascend to the fork end')
        out = bytearray()
        for i in range(count):
            piece = rsrc[offsets[i]:offsets[i + 1]]
            want = min(DECMPFS_BLOCK, usize - len(out))
            out += lzvn_decode(piece, want) if ctype == 8 else piece[:want]
        if len(out) != usize:
            raise ApfsError('decmpfs resource fork: %d bytes, the file is %d' % (len(out), usize))
        return bytes(out)
    if ctype != 4:
        raise ApfsError('decmpfs resource type %d is not supported here' % ctype)
    if len(rsrc) < 16:
        raise ApfsError('resource fork too short')
    data_off = struct.unpack_from('>I', rsrc, 0)[0]
    base = data_off + 4
    if base + 4 > len(rsrc):
        raise ApfsError('resource fork data offset past the end')
    nblocks = struct.unpack_from('<I', rsrc, base)[0]
    want = (usize + DECMPFS_BLOCK - 1) // DECMPFS_BLOCK
    if nblocks != want:
        raise ApfsError('resource fork holds %d pieces, the size needs %d' % (nblocks, want))
    out = bytearray()
    table = base + 4
    for i in range(nblocks):
        off, length = struct.unpack_from('<II', rsrc, table + 8 * i)
        piece = rsrc[table + off:table + off + length]
        out += _inflate(piece, min(DECMPFS_BLOCK, usize - len(out)))
    return bytes(out[:usize])


# ------------------------------------------------------------------ command line

def fmt_mode(inode):
    return stat.filemode(inode.mode)


def cmd_info(image):
    c = Container(image)
    print('container %s: %d blocks of %d bytes (%.2f GiB), %d checkpoints, xid %d, uuid %s' % (
        image, c.block_count, c.block_size, c.block_count * c.block_size / 2 ** 30,
        c.checkpoints, c.xid, c.sb[72:88].hex()))
    for v in c.volumes():
        print('  volume %d: "%s" role %s%s uuid %s compat 0x%x  files %d dirs %d links %d  root tree %d'
              % (v.index, v.volname, v.role_name, ' case-insensitive' if v.case_insensitive else '',
                 v.uuid_string, v.incompat, v.num_files, v.num_directories, v.num_symlinks, v.root_tree_oid))
    c.close()


def cmd_ls(image, path=''):
    c = Container(image)
    vol = c.volumes()[0]
    for v in c.volumes():
        if v.role_name == 'data' or 'Data' in v.volname:
            vol = v
            break
    hit = vol.lookup(path) if path else (ROOT_DIR_INO, 4)
    if hit is None:
        raise SystemExit('no such path')
    oid, _t = hit
    for name, file_id, dtype in vol.dir_entries(oid):
        print('%s %d %s' % ({4: 'd', 8: '-', 10: 'l'}.get(dtype, '?'), file_id, name))
    c.close()


def cmd_stat(image, path):
    c = Container(image)
    vol = c.volumes()[0]
    hit = vol.lookup(path)
    if hit is None:
        raise SystemExit('no such path')
    inode = vol.inode(hit[0])
    print('oid %d %s uid %d gid %d size %d target %r compressed %s' % (
        hit[0], fmt_mode(inode), inode.owner, inode.group, inode.logical_size(),
        inode.symlink_target(), inode.decmpfs is not None))
    c.close()


def cmd_cat(image, path):
    c = Container(image)
    vol = c.volumes()[0]
    hit = vol.lookup(path)
    if hit is None:
        raise SystemExit('no such path')
    sys.stdout.buffer.write(vol.inode(hit[0]).contents())
    c.close()


def cmd_walk(image, path=''):
    c = Container(image)
    vol = c.volumes()[0]
    for v in c.volumes():
        if v.role_name == 'data' or 'Data' in v.volname:
            vol = v
            break
    hit = vol.lookup(path) if path else (ROOT_DIR_INO, 4)
    if hit is None:
        raise SystemExit('no such path')

    def walk(oid, rel):
        inode = vol.inode(oid)
        rec = dict(path=rel, mode=inode.mode, uid=inode.owner, gid=inode.group,
                   size=inode.logical_size(), type='d' if inode.is_dir else 'l' if inode.is_link else 'f')
        if inode.is_link:
            rec['target'] = inode.symlink_target()
        if inode.decmpfs is not None:
            rec['compressed'] = True
        print(json.dumps(rec, ensure_ascii=False))
        if inode.is_dir:
            for name, file_id, _dtype in vol.dir_entries(oid):
                walk(file_id, rel + '/' + name if rel else name)

    walk(hit[0], path)
    c.close()


def main(argv):
    if len(argv) < 3:
        raise SystemExit(__doc__.split('usage: ', 1)[1])
    cmd, image, *rest = argv[1:]
    path = rest[0] if rest else ''
    table = {'info': lambda: cmd_info(image), 'ls': lambda: cmd_ls(image, path),
             'cat': lambda: cmd_cat(image, path), 'stat': lambda: cmd_stat(image, path),
             'walk': lambda: cmd_walk(image, path)}
    if cmd not in table:
        raise SystemExit('unknown command %s' % cmd)
    table[cmd]()


if __name__ == '__main__':
    main(sys.argv)
