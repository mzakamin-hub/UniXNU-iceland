"""AUTO: run render1/cmp-gesture.py's phase statistics on automated cases' USB console captures.
   gst-cmp.py <case> [case ...]   (reads runs/auto/results/<case>/console.txt; render1's script itself is not changed)"""
import sys
src = open('${ICELAND_ROOT}/build/runs/render1/cmp-gesture.py').read()
src = src.replace('open(R + f"console-{run}.txt", errors="replace")',
                  'open("${ICELAND_ROOT}/build/runs/auto/results/" + run + "/console.txt", errors="replace")')
assert 'auto/results' in src
exec(compile(src, 'cmp-gesture(auto)', 'exec'))
