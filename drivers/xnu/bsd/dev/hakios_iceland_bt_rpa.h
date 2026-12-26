/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Freestanding Bluetooth LE Resolvable Private Address (RPA) ah(k, r) synthesis
 * (Bluetooth Core Spec v5.4 Vol 3 Part H s2.2.1-2.2.2, Vol 6 Part B s1.3.2.2)
 * and 6-slot LE Extended Advertising / Continuity state tracker.
 *
 * Pure integer C11/C++17: zero floating-point (-mgeneral-regs-only safe),
 * zero heap allocation, zero external library dependencies. */
#ifndef QBT_RPA_H
#define QBT_RPA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Physical Xiaomi Pad 6S Pro (sheng) WCN7850 (hamilton 2.0, hmtbtfw20.tlv)
 * hardware limits verified read-only:
 * - le_number_supported_advertising_sets (0x203b): 16
 * - le_resolving_list_size (0x202a): 32
 * - le_maximum_advertising_data_length (0x203a): 1650 bytes
 * - le_address_generation_offloading_support: 0 (host software RPA required) */
#define QBT_ADV_SET_SLOTS 16u
#define QBT_WCN7850_RESOLVING_LIST_SIZE 32u
#define QBT_WCN7850_MAX_EXT_ADV_DATA_LEN 1650u

enum qbt_rpa_mode {
    QBT_RPA_OFF = 0,    /* Pass all 0x2035 random addresses through unchanged */
    QBT_RPA_AUTO = 1,   /* Upgrade NRPA 0x2035 using authentic 0x2027/explicit Local_IRK */
    QBT_RPA_SEEDED = 2, /* Allow board-seeded fallback IRK when 0x2027 has not run yet */
};

enum qbt_rand_addr_kind {
    QBT_RAND_ADDR_NRPA = 0,     /* MSBs 0b00, non-zero/non-all-ones 46-bit body */
    QBT_RAND_ADDR_RPA = 1,      /* MSBs 0b01, non-zero/non-all-ones 22-bit prand */
    QBT_RAND_ADDR_RESERVED = 2, /* MSBs 0b10 (RFU in Bluetooth Core Spec) */
    QBT_RAND_ADDR_STATIC = 3,   /* MSBs 0b11, non-zero/non-all-ones 46-bit body */
    QBT_RAND_ADDR_INVALID = 4,  /* Degenerate all-zero or all-ones random bits */
};

enum qbt_irk_source {
    QBT_IRK_NONE = 0,
    QBT_IRK_LEARNED_HCI = 1, /* Captured from HCI_LE_Add_Device_To_Resolving_List (0x2027) */
    QBT_IRK_EXPLICIT = 2,    /* Provisioned explicitly by host */
    QBT_IRK_SEEDED = 3,      /* Provisioned board fallback seed (active only in QBT_RPA_SEEDED) */
};

struct qbt_adv_stats {
    uint32_t rpa_mode;
    uint32_t irk_source;
    uint32_t addr_resolution_enabled;
    uint32_t configured_sets;
    uint32_t active_sets;
    uint32_t nonconn_active_sets;
    uint32_t rpa_active_sets;
    uint32_t configured_mask;
    uint32_t active_mask;
    uint32_t nonconn_mask;
    uint32_t rpa_mask;
    uint32_t continuity_mask;
    uint64_t irk_learned;
    uint64_t resolving_adds;
    uint64_t resolving_removes;
    uint64_t resolving_clears;
    uint64_t scan_rand_addrs;
    uint64_t set_rand_addrs;
    uint64_t rpa_native;
    uint64_t rpa_upgraded;
    uint64_t nrpa_passthrough;
    uint64_t static_random;
    uint64_t ext_params_sent;
    uint64_t nonconn_params_sent;
    uint64_t ext_data_sent;
    uint64_t continuity_payloads;
    uint64_t ext_enable_sent;
    uint64_t set_removes;
    uint64_t set_clears;
    uint64_t adv_cmd_replies;
    uint64_t adv_cmd_errors;
    uint16_t last_error_opcode;
    uint8_t last_error_status;
    uint8_t reserved_pad;
};

struct qbt_adv_slot {
    bool occupied;
    bool configured;
    bool enabled;
    bool connectable;
    bool scannable;
    bool anonymous;
    bool has_continuity;
    bool addr_valid;
    uint8_t handle;
    uint8_t own_addr_type;
    uint8_t addr_kind;
    bool rpa_upgraded;
    uint16_t props;
    uint16_t last_data_len;
    uint32_t last_prand24;
    uint8_t pending_handle_check;
    uint8_t pad[3];
    uint64_t last_addr_ns;
    uint64_t touch_seq;
};

struct qbt_rpa_engine {
    uint32_t mode;
    bool has_learned_irk;
    bool has_explicit_irk;
    bool has_seed_irk;
    bool addr_resolution_enabled;
    uint8_t learned_irk_le[16];
    uint8_t explicit_irk_le[16];
    uint8_t seed_irk_le[16];
    uint64_t prng_state;
    uint64_t touch_clock;
    int16_t last_tx_set_addr_handle;
    struct qbt_adv_slot slots[QBT_ADV_SET_SLOTS];
};

static inline void qbt_rpa_secure_wipe(void *ptr, size_t len) {
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    for (size_t i = 0; i < len; ++i) {
        p[i] = 0u;
    }
}

static inline void qbt_rpa_copy(uint8_t *dst, const uint8_t *src, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        dst[i] = src[i];
    }
}

static inline bool qbt_rpa_irk_nonzero(const uint8_t irk[16]) {
    if (!irk) return false;
    uint8_t acc = 0u;
    for (unsigned i = 0; i < 16u; ++i) {
        acc |= irk[i];
    }
    return acc != 0u;
}

/* FIPS-197 AES-128 forward S-box. */
static inline uint8_t qbt_aes_sbox(uint8_t x) {
    static const uint8_t kSbox[256] = {
        0x63u,0x7cu,0x77u,0x7bu,0xf2u,0x6bu,0x6fu,0xc5u,0x30u,0x01u,0x67u,0x2bu,0xfeu,0xd7u,0xabu,0x76u,
        0xcau,0x82u,0xc9u,0x7du,0xfau,0x59u,0x47u,0xf0u,0xadu,0xd4u,0xa2u,0xafu,0x9cu,0xa4u,0x72u,0xc0u,
        0xb7u,0xfdu,0x93u,0x26u,0x36u,0x3fu,0xf7u,0xccu,0x34u,0xa5u,0xe5u,0xf1u,0x71u,0xd8u,0x31u,0x15u,
        0x04u,0xc7u,0x23u,0xc3u,0x18u,0x96u,0x05u,0x9au,0x07u,0x12u,0x80u,0xe2u,0xebu,0x27u,0xb2u,0x75u,
        0x09u,0x83u,0x2cu,0x1au,0x1bu,0x6eu,0x5au,0xa0u,0x52u,0x3bu,0xd6u,0xb3u,0x29u,0xe3u,0x2fu,0x84u,
        0x53u,0xd1u,0x00u,0xedu,0x20u,0xfcu,0xb1u,0x5bu,0x6au,0xcbu,0xbeu,0x39u,0x4au,0x4cu,0x58u,0xcfu,
        0xd0u,0xefu,0xaau,0xfbu,0x43u,0x4du,0x33u,0x85u,0x45u,0xf9u,0x02u,0x7fu,0x50u,0x3cu,0x9fu,0xa8u,
        0x51u,0xa3u,0x40u,0x8fu,0x92u,0x9du,0x38u,0xf5u,0xbcu,0xb6u,0xdau,0x21u,0x10u,0xffu,0xf3u,0xd2u,
        0xcdu,0x0cu,0x13u,0xecu,0x5fu,0x97u,0x44u,0x17u,0xc4u,0xa7u,0x7eu,0x3du,0x64u,0x5du,0x19u,0x73u,
        0x60u,0x81u,0x4fu,0xdcu,0x22u,0x2au,0x90u,0x88u,0x46u,0xeeu,0xb8u,0x14u,0xdeu,0x5eu,0x0bu,0xdbu,
        0xe0u,0x32u,0x3au,0x0au,0x49u,0x06u,0x24u,0x5cu,0xc2u,0xd3u,0xacu,0x62u,0x91u,0x95u,0xe4u,0x79u,
        0xe7u,0xc8u,0x37u,0x6du,0x8du,0xd5u,0x4eu,0xa9u,0x6cu,0x56u,0xf4u,0xeau,0x65u,0x7au,0xaeu,0x08u,
        0xbau,0x78u,0x25u,0x2eu,0x1cu,0xa6u,0xb4u,0xc6u,0xe8u,0xddu,0x74u,0x1fu,0x4bu,0xbdu,0x8bu,0x8au,
        0x70u,0x3eu,0xb5u,0x66u,0x48u,0x03u,0xf6u,0x0eu,0x61u,0x35u,0x57u,0xb9u,0x86u,0xc1u,0x1du,0x9eu,
        0xe1u,0xf8u,0x98u,0x11u,0x69u,0xd9u,0x8eu,0x94u,0x9bu,0x1eu,0x87u,0xe9u,0xceu,0x55u,0x28u,0xdfu,
        0x8cu,0xa1u,0x89u,0x0du,0xbfu,0xe6u,0x42u,0x68u,0x41u,0x99u,0x2du,0x0fu,0xb0u,0x54u,0xbbu,0x16u
    };
    return kSbox[x];
}

static inline uint8_t qbt_aes_xtime(uint8_t x) {
    uint32_t v = (uint32_t)x;
    return (uint8_t)(((v << 1) ^ (((v >> 7) & 1u) * 0x1bu)) & 0xffu);
}

/* FIPS-197 AES-128 single-block encryption (big-endian / MSO at index 0).
 * Equivalent to Bluetooth Core Spec Vol 3 Part H s2.2.1 e(key, plaintextData). */
static inline void qbt_aes128_encrypt_be(const uint8_t key_be[16],
                                         const uint8_t plain_be[16],
                                         uint8_t out_be[16]) {
    static const uint8_t kRcon[10] = {
        0x01u, 0x02u, 0x04u, 0x08u, 0x10u, 0x20u, 0x40u, 0x80u, 0x1bu, 0x36u
    };
    uint8_t rk[176];
    uint8_t s[16];

    qbt_rpa_copy(rk, key_be, 16u);
    for (unsigned i = 4u; i < 44u; ++i) {
        uint8_t t0 = rk[(i - 1u) * 4u + 0u];
        uint8_t t1 = rk[(i - 1u) * 4u + 1u];
        uint8_t t2 = rk[(i - 1u) * 4u + 2u];
        uint8_t t3 = rk[(i - 1u) * 4u + 3u];
        if ((i & 3u) == 0u) {
            uint8_t rot = t0;
            t0 = (uint8_t)(qbt_aes_sbox(t1) ^ kRcon[(i / 4u) - 1u]);
            t1 = qbt_aes_sbox(t2);
            t2 = qbt_aes_sbox(t3);
            t3 = qbt_aes_sbox(rot);
        }
        rk[i * 4u + 0u] = (uint8_t)(rk[(i - 4u) * 4u + 0u] ^ t0);
        rk[i * 4u + 1u] = (uint8_t)(rk[(i - 4u) * 4u + 1u] ^ t1);
        rk[i * 4u + 2u] = (uint8_t)(rk[(i - 4u) * 4u + 2u] ^ t2);
        rk[i * 4u + 3u] = (uint8_t)(rk[(i - 4u) * 4u + 3u] ^ t3);
    }

    for (unsigned i = 0u; i < 16u; ++i) {
        s[i] = (uint8_t)(plain_be[i] ^ rk[i]);
    }

    for (unsigned round = 1u; round <= 10u; ++round) {
        uint8_t t[16];
        for (unsigned i = 0u; i < 16u; ++i) {
            t[i] = qbt_aes_sbox(s[i]);
        }
        /* ShiftRows (column-major state: s[col * 4 + row]) */
        s[0]  = t[0];  s[4]  = t[4];  s[8]  = t[8];  s[12] = t[12];
        s[1]  = t[5];  s[5]  = t[9];  s[9]  = t[13]; s[13] = t[1];
        s[2]  = t[10]; s[6]  = t[14]; s[10] = t[2];  s[14] = t[6];
        s[3]  = t[15]; s[7]  = t[3];  s[11] = t[7];  s[15] = t[11];

        if (round < 10u) {
            for (unsigned c = 0u; c < 16u; c += 4u) {
                uint8_t a0 = s[c + 0u], a1 = s[c + 1u], a2 = s[c + 2u], a3 = s[c + 3u];
                uint8_t all = (uint8_t)(a0 ^ a1 ^ a2 ^ a3);
                s[c + 0u] = (uint8_t)(a0 ^ all ^ qbt_aes_xtime((uint8_t)(a0 ^ a1)));
                s[c + 1u] = (uint8_t)(a1 ^ all ^ qbt_aes_xtime((uint8_t)(a1 ^ a2)));
                s[c + 2u] = (uint8_t)(a2 ^ all ^ qbt_aes_xtime((uint8_t)(a2 ^ a3)));
                s[c + 3u] = (uint8_t)(a3 ^ all ^ qbt_aes_xtime((uint8_t)(a3 ^ a0)));
            }
        }

        const uint8_t *rkp = rk + round * 16u;
        for (unsigned i = 0u; i < 16u; ++i) {
            s[i] = (uint8_t)(s[i] ^ rkp[i]);
        }
    }

    qbt_rpa_copy(out_be, s, 16u);
    qbt_rpa_secure_wipe(rk, sizeof(rk));
    qbt_rpa_secure_wipe(s, sizeof(s));
}

/* Bluetooth Core Spec Vol 3 Part H s2.2.2 ah(k, r) in MSO-first representation:
 * r' = padding(104 zero bits) || r(24 bits); ah(k, r) = e(k, r') mod 2^24. */
static inline void qbt_rpa_ah_be(const uint8_t irk_be[16],
                                 const uint8_t prand_be[3],
                                 uint8_t hash_be[3]) {
    uint8_t r_prime[16];
    uint8_t enc[16];
    for (unsigned i = 0u; i < 13u; ++i) {
        r_prime[i] = 0u;
    }
    r_prime[13] = prand_be[0];
    r_prime[14] = prand_be[1];
    r_prime[15] = prand_be[2];
    qbt_aes128_encrypt_be(irk_be, r_prime, enc);
    hash_be[0] = enc[13];
    hash_be[1] = enc[14];
    hash_be[2] = enc[15];
    qbt_rpa_secure_wipe(r_prime, sizeof(r_prime));
    qbt_rpa_secure_wipe(enc, sizeof(enc));
}

/* Classify a 6-octet HCI little-endian random BD_ADDR (Vol 6 Part B s1.3.2). */
static inline unsigned qbt_rpa_classify_le(const uint8_t addr_le[6]) {
    if (!addr_le) return QBT_RAND_ADDR_INVALID;
    unsigned top2 = ((unsigned)addr_le[5] >> 6) & 3u;
    uint32_t rand22 = (uint32_t)addr_le[3] |
                      ((uint32_t)addr_le[4] << 8) |
                      (((uint32_t)addr_le[5] & 0x3fu) << 16);
    if (top2 == 1u) {
        /* RPA: prand[23:22] == 0b01; random 22 bits must have >=1 zero and >=1 one. */
        if (rand22 == 0u || rand22 == 0x3fffffu) return QBT_RAND_ADDR_INVALID;
        return QBT_RAND_ADDR_RPA;
    }
    if (top2 == 2u) {
        return QBT_RAND_ADDR_RESERVED;
    }
    /* NRPA (0b00) or Static Random (0b11): 46 random bits must not be all-0 or all-1. */
    bool low24_zero = ((uint32_t)addr_le[0] | (uint32_t)addr_le[1] | (uint32_t)addr_le[2]) == 0u;
    bool low24_ones = ((uint32_t)addr_le[0] & (uint32_t)addr_le[1] & (uint32_t)addr_le[2]) == 0xffu;
    if ((low24_zero && rand22 == 0u) || (low24_ones && rand22 == 0x3fffffu)) {
        return QBT_RAND_ADDR_INVALID;
    }
    return (top2 == 0u) ? QBT_RAND_ADDR_NRPA : QBT_RAND_ADDR_STATIC;
}

/* Normalize raw entropy bits into a spec-compliant 24-bit RPA prand:
 * bits [23:22] == 0b01 (0x400000), bits [21:0] in [0x000001, 0x3ffffe]. */
static inline uint32_t qbt_rpa_normalize_prand24(uint32_t raw_bits) {
    uint32_t r22 = raw_bits & 0x3fffffu;
    if (r22 == 0u) {
        r22 = 1u;
    } else if (r22 == 0x3fffffu) {
        r22 = 0x3ffffeu;
    }
    return 0x400000u | r22;
}

/* Generate a 6-octet HCI little-endian RPA from a 16-octet HCI little-endian IRK
 * (Vol 4 Part E s5.2 / s7.8.38 / s7.8.52 & Vol 6 Part B s1.3.2.2):
 * addr_le[0..2] = localHash (LSO..MSO), addr_le[3..5] = prand (LSO..MSO). */
static inline bool qbt_rpa_generate_le(const uint8_t irk_le[16],
                                       uint32_t prand24,
                                       uint8_t addr_le[6]) {
    if (!addr_le || !qbt_rpa_irk_nonzero(irk_le)) return false;
    uint32_t p24 = qbt_rpa_normalize_prand24(prand24);
    uint8_t irk_be[16];
    uint8_t prand_be[3];
    uint8_t hash_be[3];

    for (unsigned i = 0u; i < 16u; ++i) {
        irk_be[i] = irk_le[15u - i];
    }
    prand_be[0] = (uint8_t)((p24 >> 16) & 0xffu);
    prand_be[1] = (uint8_t)((p24 >> 8) & 0xffu);
    prand_be[2] = (uint8_t)(p24 & 0xffu);

    qbt_rpa_ah_be(irk_be, prand_be, hash_be);
    qbt_rpa_secure_wipe(irk_be, sizeof(irk_be));

    addr_le[0] = hash_be[2];
    addr_le[1] = hash_be[1];
    addr_le[2] = hash_be[0];
    addr_le[3] = prand_be[2];
    addr_le[4] = prand_be[1];
    addr_le[5] = prand_be[0];
    qbt_rpa_secure_wipe(hash_be, sizeof(hash_be));
    return true;
}

/* Constant-time resolution check for an HCI little-endian RPA against an HCI little-endian IRK. */
static inline bool qbt_rpa_resolve_le(const uint8_t irk_le[16], const uint8_t addr_le[6]) {
    if (!addr_le || !qbt_rpa_irk_nonzero(irk_le)) return false;
    if (qbt_rpa_classify_le(addr_le) != QBT_RAND_ADDR_RPA) return false;
    uint8_t irk_be[16];
    uint8_t prand_be[3];
    uint8_t hash_be[3];
    for (unsigned i = 0u; i < 16u; ++i) {
        irk_be[i] = irk_le[15u - i];
    }
    prand_be[0] = addr_le[5];
    prand_be[1] = addr_le[4];
    prand_be[2] = addr_le[3];
    qbt_rpa_ah_be(irk_be, prand_be, hash_be);
    qbt_rpa_secure_wipe(irk_be, sizeof(irk_be));

    uint8_t diff = (uint8_t)((addr_le[0] ^ hash_be[2]) |
                             (addr_le[1] ^ hash_be[1]) |
                             (addr_le[2] ^ hash_be[0]));
    qbt_rpa_secure_wipe(hash_be, sizeof(hash_be));
    return diff == 0u;
}

/* SplitMix64 mixer used to combine host NRPA entropy with monotonic timestamp & set handle. */
static inline uint64_t qbt_rpa_mix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static inline void qbt_rpa_init(struct qbt_rpa_engine *eng) {
    if (!eng) return;
    uint8_t *raw = (uint8_t *)eng;
    for (size_t i = 0; i < sizeof(*eng); ++i) {
        raw[i] = 0u;
    }
    eng->mode = QBT_RPA_AUTO;
    eng->prng_state = 0x517cc1b727220a95ULL;
    eng->last_tx_set_addr_handle = -1;
}

static inline void qbt_rpa_wipe(struct qbt_rpa_engine *eng) {
    if (!eng) return;
    qbt_rpa_secure_wipe(eng, sizeof(*eng));
    eng->last_tx_set_addr_handle = -1;
}

static inline const uint8_t *qbt_rpa_active_irk(const struct qbt_rpa_engine *eng,
                                                unsigned *source_out) {
    if (!eng) {
        if (source_out) *source_out = QBT_IRK_NONE;
        return NULL;
    }
    if (eng->has_learned_irk) {
        if (source_out) *source_out = QBT_IRK_LEARNED_HCI;
        return eng->learned_irk_le;
    }
    if (eng->has_explicit_irk) {
        if (source_out) *source_out = QBT_IRK_EXPLICIT;
        return eng->explicit_irk_le;
    }
    if (eng->mode == QBT_RPA_SEEDED && eng->has_seed_irk) {
        if (source_out) *source_out = QBT_IRK_SEEDED;
        return eng->seed_irk_le;
    }
    if (source_out) *source_out = QBT_IRK_NONE;
    return NULL;
}

static inline void qbt_rpa_refresh_summary(const struct qbt_rpa_engine *eng,
                                           struct qbt_adv_stats *stats) {
    if (!eng || !stats) return;
    unsigned src = QBT_IRK_NONE;
    (void)qbt_rpa_active_irk(eng, &src);
    stats->rpa_mode = eng->mode;
    stats->irk_source = src;
    stats->addr_resolution_enabled = eng->addr_resolution_enabled ? 1u : 0u;

    uint32_t cfg = 0u, act = 0u, nc_act = 0u, rpa_act = 0u;
    uint32_t cfg_m = 0u, act_m = 0u, nc_m = 0u, rpa_m = 0u, cont_m = 0u;
    for (unsigned i = 0u; i < QBT_ADV_SET_SLOTS; ++i) {
        const struct qbt_adv_slot *s = &eng->slots[i];
        if (!s->occupied) continue;
        uint32_t bit = (s->handle < 32u) ? (1u << s->handle) : (1u << (24u + (i & 7u)));
        if (s->configured) {
            cfg++;
            cfg_m |= bit;
            if (!s->connectable) nc_m |= bit;
        }
        if (s->has_continuity) cont_m |= bit;
        if (s->addr_valid && s->addr_kind == QBT_RAND_ADDR_RPA) rpa_m |= bit;
        if (s->enabled) {
            act++;
            act_m |= bit;
            if (!s->connectable) nc_act++;
            if (s->addr_valid && s->addr_kind == QBT_RAND_ADDR_RPA) rpa_act++;
        }
    }
    stats->configured_sets = cfg;
    stats->active_sets = act;
    stats->nonconn_active_sets = nc_act;
    stats->rpa_active_sets = rpa_act;
    stats->configured_mask = cfg_m;
    stats->active_mask = act_m;
    stats->nonconn_mask = nc_m;
    stats->rpa_mask = rpa_m;
    stats->continuity_mask = cont_m;
}

static inline bool qbt_rpa_set_mode(struct qbt_rpa_engine *eng,
                                    unsigned mode,
                                    struct qbt_adv_stats *stats) {
    if (!eng || mode > QBT_RPA_SEEDED) return false;
    eng->mode = mode;
    if (stats) qbt_rpa_refresh_summary(eng, stats);
    return true;
}

static inline bool qbt_rpa_set_irk(struct qbt_rpa_engine *eng,
                                   const uint8_t irk_le[16],
                                   bool is_seed_fallback,
                                   struct qbt_adv_stats *stats) {
    if (!eng) return false;
    if (!irk_le || !qbt_rpa_irk_nonzero(irk_le)) {
        if (is_seed_fallback) {
            qbt_rpa_secure_wipe(eng->seed_irk_le, 16u);
            eng->has_seed_irk = false;
        } else {
            qbt_rpa_secure_wipe(eng->explicit_irk_le, 16u);
            eng->has_explicit_irk = false;
        }
        if (stats) qbt_rpa_refresh_summary(eng, stats);
        return true;
    }
    if (is_seed_fallback) {
        qbt_rpa_copy(eng->seed_irk_le, irk_le, 16u);
        eng->has_seed_irk = true;
    } else {
        qbt_rpa_copy(eng->explicit_irk_le, irk_le, 16u);
        eng->has_explicit_irk = true;
    }
    if (stats) qbt_rpa_refresh_summary(eng, stats);
    return true;
}

/* Derive a deterministic board fallback seed IRK from non-zero board bytes using
 * two domain-separated AES-128 PRF blocks so raw hardware identifiers cannot be
 * inverted from the derived fallback IRK. */
static inline bool qbt_rpa_derive_seed_irk_le(const uint8_t *seed,
                                              size_t seed_len,
                                              uint8_t out_irk_le[16]) {
    if (!seed || !seed_len || !out_irk_le) return false;
    uint8_t nonzero = 0u;
    uint64_t h0 = 0x6a09e667f3bcc908ULL;
    uint64_t h1 = 0xbb67ae8584caa73bULL;
    for (size_t i = 0; i < seed_len; ++i) {
        nonzero |= seed[i];
        h0 = qbt_rpa_mix64(h0 ^ ((uint64_t)seed[i] + ((uint64_t)i << 8)));
        h1 = qbt_rpa_mix64(h1 ^ ((uint64_t)seed[i] * 0x100000001b3ULL + (uint64_t)i));
    }
    if (!nonzero) return false;
    /* Fixed public domain constant "UniXNU-BLE-RPA-1" in ASCII. */
    static const uint8_t kDomain[16] = {
        0x55u,0x6eu,0x69u,0x58u,0x4eu,0x55u,0x2du,0x42u,
        0x4cu,0x45u,0x2du,0x52u,0x50u,0x41u,0x2du,0x31u
    };
    uint8_t key_be[16];
    for (unsigned i = 0u; i < 8u; ++i) {
        key_be[i]      = (uint8_t)((h0 >> ((7u - i) * 8u)) & 0xffu);
        key_be[8u + i] = (uint8_t)((h1 >> ((7u - i) * 8u)) & 0xffu);
    }
    qbt_aes128_encrypt_be(key_be, kDomain, out_irk_le);
    qbt_rpa_secure_wipe(key_be, sizeof(key_be));
    if (!qbt_rpa_irk_nonzero(out_irk_le)) {
        out_irk_le[0] = 1u;
    }
    return true;
}

static inline struct qbt_adv_slot *qbt_rpa_find_slot(struct qbt_rpa_engine *eng,
                                                     uint8_t handle,
                                                     bool create) {
    for (unsigned i = 0u; i < QBT_ADV_SET_SLOTS; ++i) {
        if (eng->slots[i].occupied && eng->slots[i].handle == handle) {
            eng->slots[i].touch_seq = ++eng->touch_clock;
            return &eng->slots[i];
        }
    }
    if (!create) return NULL;
    for (unsigned i = 0u; i < QBT_ADV_SET_SLOTS; ++i) {
        if (!eng->slots[i].occupied) {
            uint8_t *raw = (uint8_t *)&eng->slots[i];
            for (size_t k = 0; k < sizeof(eng->slots[i]); ++k) raw[k] = 0u;
            eng->slots[i].occupied = true;
            eng->slots[i].handle = handle;
            eng->slots[i].touch_seq = ++eng->touch_clock;
            return &eng->slots[i];
        }
    }
    /* Evict oldest disabled/unconfigured slot first, else LRU slot. */
    unsigned victim = 0u;
    for (unsigned i = 1u; i < QBT_ADV_SET_SLOTS; ++i) {
        bool v_busy = eng->slots[victim].enabled;
        bool i_busy = eng->slots[i].enabled;
        if (v_busy && !i_busy) {
            victim = i;
        } else if (v_busy == i_busy && eng->slots[i].touch_seq < eng->slots[victim].touch_seq) {
            victim = i;
        }
    }
    uint8_t *raw = (uint8_t *)&eng->slots[victim];
    for (size_t k = 0; k < sizeof(eng->slots[victim]); ++k) raw[k] = 0u;
    eng->slots[victim].occupied = true;
    eng->slots[victim].handle = handle;
    eng->slots[victim].touch_seq = ++eng->touch_clock;
    return &eng->slots[victim];
}

/* Scan AD structures for Apple Continuity Manufacturer Specific Data (AD type 0xFF,
 * Company ID 0x004C Apple Inc.) without storing or logging payload bytes. */
static inline bool qbt_rpa_payload_has_apple_continuity(const uint8_t *ad, size_t len) {
    size_t off = 0u;
    while (off < len) {
        uint8_t field_len = ad[off++];
        if (field_len == 0u) continue;
        if (field_len > len - off) break;
        if (field_len >= 4u && ad[off] == 0xffu && ad[off + 1u] == 0x4cu && ad[off + 2u] == 0x00u) {
            return true;
        }
        off += field_len;
    }
    return false;
}

/* Inspect and optionally upgrade an H4-stripped outgoing HCI command:
 * cmd = [op_lo, op_hi, plen, params...], len = 3 + plen.
 * Returns true if cmd was rewritten in-place (NRPA -> RPA upgrade on 0x2035). */
static inline bool qbt_rpa_process_tx_cmd(struct qbt_rpa_engine *eng,
                                          uint8_t *cmd,
                                          size_t len,
                                          uint64_t now_ns,
                                          struct qbt_adv_stats *stats) {
    if (!eng || !cmd || len < 3u) return false;
    uint16_t op = (uint16_t)((uint32_t)cmd[0] | ((uint32_t)cmd[1] << 8));
    uint8_t plen = cmd[2];
    if (len != (size_t)plen + 3u) return false;

    bool rewritten = false;

    switch (op) {
    case 0x0c03u: /* HCI_Reset */
        if (plen == 0u) {
            for (unsigned i = 0u; i < QBT_ADV_SET_SLOTS; ++i) {
                uint8_t *raw = (uint8_t *)&eng->slots[i];
                for (size_t k = 0; k < sizeof(eng->slots[i]); ++k) raw[k] = 0u;
            }
            eng->addr_resolution_enabled = false;
            eng->last_tx_set_addr_handle = -1;
        }
        break;

    case 0x2005u: /* HCI_LE_Set_Random_Address (scanner / global random address) */
        if (plen == 6u && stats) {
            stats->scan_rand_addrs++;
        }
        break;

    case 0x2027u: /* HCI_LE_Add_Device_To_Resolving_List */
        if (plen == 39u) {
            const uint8_t *local_irk = cmd + 3u + 23u;
            if (stats) stats->resolving_adds++;
            if (qbt_rpa_irk_nonzero(local_irk)) {
                qbt_rpa_copy(eng->learned_irk_le, local_irk, 16u);
                eng->has_learned_irk = true;
                if (stats) stats->irk_learned++;
            }
        }
        break;

    case 0x2028u: /* HCI_LE_Remove_Device_From_Resolving_List */
        if (plen == 7u && stats) {
            stats->resolving_removes++;
        }
        break;

    case 0x2029u: /* HCI_LE_Clear_Resolving_List */
        if (plen == 0u) {
            qbt_rpa_secure_wipe(eng->learned_irk_le, sizeof(eng->learned_irk_le));
            eng->has_learned_irk = false;
            if (stats) stats->resolving_clears++;
        }
        break;

    case 0x202du: /* HCI_LE_Set_Address_Resolution_Enable */
        if (plen == 1u) {
            eng->addr_resolution_enabled = (cmd[3] != 0u);
        }
        break;

    case 0x2035u: /* HCI_LE_Set_Advertising_Set_Random_Address */
        if (plen == 7u && cmd[3] <= 0xefu) {
            uint8_t handle = cmd[3];
            uint8_t *addr = cmd + 4u;
            unsigned kind = qbt_rpa_classify_le(addr);
            struct qbt_adv_slot *slot = qbt_rpa_find_slot(eng, handle, true);
            eng->last_tx_set_addr_handle = (int16_t)handle;
            if (stats) stats->set_rand_addrs++;

            if (kind == QBT_RAND_ADDR_RPA) {
                if (stats) stats->rpa_native++;
                if (slot) {
                    slot->addr_valid = true;
                    slot->addr_kind = QBT_RAND_ADDR_RPA;
                    slot->rpa_upgraded = false;
                    slot->last_addr_ns = now_ns;
                    slot->pending_handle_check = slot->configured ? 0u : 1u;
                }
            } else if (kind == QBT_RAND_ADDR_STATIC) {
                if (stats) stats->static_random++;
                if (slot) {
                    slot->addr_valid = true;
                    slot->addr_kind = QBT_RAND_ADDR_STATIC;
                    slot->rpa_upgraded = false;
                    slot->last_addr_ns = now_ns;
                    slot->pending_handle_check = slot->configured ? 0u : 1u;
                }
            } else {
                /* NRPA (0b00) or degenerate fallback (e.g. secondary IRK == 0). */
                unsigned irk_src = QBT_IRK_NONE;
                const uint8_t *irk = (eng->mode != QBT_RPA_OFF)
                                         ? qbt_rpa_active_irk(eng, &irk_src)
                                         : NULL;
                bool allow_upgrade = (irk != NULL) && (!slot || !slot->anonymous);
                if (allow_upgrade) {
                    uint64_t host_entropy = (uint64_t)addr[0] |
                                            ((uint64_t)addr[1] << 8) |
                                            ((uint64_t)addr[2] << 16) |
                                            ((uint64_t)addr[3] << 24) |
                                            ((uint64_t)addr[4] << 32) |
                                            ((uint64_t)addr[5] << 40);
                    eng->prng_state = qbt_rpa_mix64(
                        eng->prng_state ^ host_entropy ^ now_ns ^ ((uint64_t)handle << 48));
                    uint32_t p24 = qbt_rpa_normalize_prand24((uint32_t)(eng->prng_state >> 16));
                    if (slot && p24 == slot->last_prand24) {
                        eng->prng_state = qbt_rpa_mix64(eng->prng_state ^ 0xa5a55a5af0f00f0fULL);
                        p24 = qbt_rpa_normalize_prand24((uint32_t)(eng->prng_state >> 16));
                        if (p24 == slot->last_prand24) {
                            uint32_t next22 = ((p24 & 0x3fffffu) % 0x3ffffeu) + 1u;
                            p24 = 0x400000u | next22;
                        }
                    }
                    if (qbt_rpa_generate_le(irk, p24, addr)) {
                        rewritten = true;
                        if (stats) stats->rpa_upgraded++;
                        if (slot) {
                            slot->addr_valid = true;
                            slot->addr_kind = QBT_RAND_ADDR_RPA;
                            slot->rpa_upgraded = true;
                            slot->last_prand24 = p24;
                            slot->last_addr_ns = now_ns;
                            slot->pending_handle_check = slot->configured ? 0u : 1u;
                        }
                    }
                }
                if (!rewritten) {
                    if (stats) stats->nrpa_passthrough++;
                    if (slot) {
                        slot->addr_valid = (kind == QBT_RAND_ADDR_NRPA);
                        slot->addr_kind = (uint8_t)kind;
                        slot->rpa_upgraded = false;
                        slot->last_addr_ns = now_ns;
                        slot->pending_handle_check = slot->configured ? 0u : 1u;
                    }
                }
            }
        }
        break;

    case 0x2036u: /* HCI_LE_Set_Extended_Advertising_Parameters */
    case 0x207fu: /* HCI_LE_Set_Extended_Advertising_Parameters [v2] */
        if (((op == 0x2036u && plen == 25u) || (op == 0x207fu && plen >= 25u)) && cmd[3] <= 0xefu) {
            uint8_t handle = cmd[3];
            uint16_t props = (uint16_t)((uint32_t)cmd[4] | ((uint32_t)cmd[5] << 8));
            struct qbt_adv_slot *slot = qbt_rpa_find_slot(eng, handle, true);
            if (slot) {
                slot->configured = true;
                slot->pending_handle_check = 0u;
                slot->props = props;
                slot->connectable = (props & 0x0001u) != 0u;
                slot->scannable = (props & 0x0002u) != 0u;
                slot->anonymous = (props & 0x0020u) != 0u;
                slot->own_addr_type = cmd[12];
            }
            if (stats) {
                stats->ext_params_sent++;
                if ((props & 0x0001u) == 0u) stats->nonconn_params_sent++;
            }
        }
        break;

    case 0x2037u: /* HCI_LE_Set_Extended_Advertising_Data (Vol 4 Part E s7.8.54) */
        if (plen >= 4u && cmd[3] <= 0xefu) {
            uint8_t handle = cmd[3];
            uint8_t operation = cmd[4];
            uint8_t data_len = cmd[6];
            if (operation <= 4u && (size_t)data_len + 4u == (size_t)plen) {
                struct qbt_adv_slot *slot = qbt_rpa_find_slot(eng, handle, true);
                bool is_cont = qbt_rpa_payload_has_apple_continuity(cmd + 7u, data_len);
                if (slot) {
                    if (operation == 3u || operation == 1u) {
                        /* Complete (0x03) or First fragment (0x01) replaces prior chain. */
                        slot->last_data_len = data_len;
                        slot->has_continuity = is_cont;
                    } else if (operation == 0u || operation == 2u) {
                        /* Intermediate (0x00) or Last fragment (0x02) accumulates up to 1650 B. */
                        uint32_t sum = (uint32_t)slot->last_data_len + (uint32_t)data_len;
                        if (sum > QBT_WCN7850_MAX_EXT_ADV_DATA_LEN) {
                            sum = QBT_WCN7850_MAX_EXT_ADV_DATA_LEN;
                        }
                        slot->last_data_len = (uint16_t)sum;
                        if (is_cont) slot->has_continuity = true;
                    }
                    /* Operation 0x04 (Unchanged data, DID refresh only) preserves length & Continuity flag. */
                }
                if (stats) {
                    stats->ext_data_sent++;
                    if (is_cont) stats->continuity_payloads++;
                }
            }
        }
        break;

    case 0x2039u: /* HCI_LE_Set_Extended_Advertising_Enable */
        if (plen >= 2u) {
            bool enable = (cmd[3] != 0u);
            uint8_t num_sets = cmd[4];
            if (plen == 2u + (unsigned)num_sets * 4u) {
                if (stats) stats->ext_enable_sent++;
                if (!enable && num_sets == 0u) {
                    /* Vol 4 Part E s7.8.56: Enable=0, Number_of_Sets=0 disables all enabled sets. */
                    for (unsigned i = 0u; i < QBT_ADV_SET_SLOTS; ++i) {
                        if (eng->slots[i].occupied) eng->slots[i].enabled = false;
                    }
                } else {
                    for (unsigned s_idx = 0u; s_idx < num_sets; ++s_idx) {
                        uint8_t handle = cmd[5u + s_idx * 4u];
                        struct qbt_adv_slot *slot = qbt_rpa_find_slot(eng, handle, enable);
                        if (slot) slot->enabled = enable;
                    }
                }
            }
        }
        break;

    case 0x203cu: /* HCI_LE_Remove_Advertising_Set */
        if (plen == 1u) {
            struct qbt_adv_slot *slot = qbt_rpa_find_slot(eng, cmd[3], false);
            if (slot) {
                uint8_t *raw = (uint8_t *)slot;
                for (size_t k = 0; k < sizeof(*slot); ++k) raw[k] = 0u;
            }
            if (stats) stats->set_removes++;
        }
        break;

    case 0x203du: /* HCI_LE_Clear_Advertising_Sets */
        if (plen == 0u) {
            for (unsigned i = 0u; i < QBT_ADV_SET_SLOTS; ++i) {
                uint8_t *raw = (uint8_t *)&eng->slots[i];
                for (size_t k = 0; k < sizeof(eng->slots[i]); ++k) raw[k] = 0u;
            }
            if (stats) stats->set_clears++;
        }
        break;

    default:
        break;
    }

    if (stats) {
        qbt_rpa_refresh_summary(eng, stats);
    }
    return rewritten;
}

/* Track controller replies (Command Complete 0x0e / Command Status 0x0f) and LE
 * Advertising Set Terminated meta-events (0x3e subevent 0x12) without altering packets. */
static inline void qbt_rpa_process_rx_event(struct qbt_rpa_engine *eng,
                                            const uint8_t *evt,
                                            size_t len,
                                            struct qbt_adv_stats *stats) {
    if (!eng || !evt || len < 2u) return;

    if ((evt[0] == 0x0eu && len >= 6u) || (evt[0] == 0x0fu && len >= 6u)) {
        unsigned op_off = (evt[0] == 0x0eu) ? 3u : 4u;
        unsigned st_off = (evt[0] == 0x0eu) ? 5u : 2u;
        uint16_t op = (uint16_t)((uint32_t)evt[op_off] | ((uint32_t)evt[op_off + 1u] << 8));
        uint8_t status = evt[st_off];
        bool is_adv_op = (op >= 0x2027u && op <= 0x202du) ||
                         (op >= 0x2035u && op <= 0x203du) ||
                         (op == 0x207fu);
        if (is_adv_op) {
            if (stats) {
                stats->adv_cmd_replies++;
                if (status != 0u) {
                    stats->adv_cmd_errors++;
                    stats->last_error_opcode = op;
                    stats->last_error_status = status;
                }
            }
            if (op == 0x2035u) {
                if (status != 0u && eng->last_tx_set_addr_handle >= 0) {
                    /* Controller rejected 0x2035 (e.g. 0x42 Unknown Advertising Identifier
                     * during pre-creation address refresh); drop speculative unconfigured slot. */
                    struct qbt_adv_slot *slot =
                        qbt_rpa_find_slot(eng, (uint8_t)eng->last_tx_set_addr_handle, false);
                    if (slot && !slot->configured && slot->pending_handle_check) {
                        uint8_t *raw = (uint8_t *)slot;
                        for (size_t k = 0; k < sizeof(*slot); ++k) raw[k] = 0u;
                    }
                }
                eng->last_tx_set_addr_handle = -1;
            }
            if (stats) qbt_rpa_refresh_summary(eng, stats);
        }
    } else if (evt[0] == 0x3eu && len >= 5u && evt[2] == 0x12u) {
        /* HCI_LE_Advertising_Set_Terminated (subevent 0x12): [0x3e, plen, 0x12, status, handle, ...] */
        uint8_t handle = evt[4];
        struct qbt_adv_slot *slot = qbt_rpa_find_slot(eng, handle, false);
        if (slot) {
            slot->enabled = false;
            if (stats) qbt_rpa_refresh_summary(eng, stats);
        }
    }
}

#ifdef __cplusplus
}
#endif

#endif /* QBT_RPA_H */
