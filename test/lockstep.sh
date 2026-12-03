#!/bin/sh
# Byte-for-byte check of the native build against the Python reference emulator.
# usage: test/lockstep.sh PATH_TO_RECOMP_PACKAGE_TOOLS ISLAND FRAMES SEED
# (run from the project folder after build.py and the CMake build)
TOOLS=$1; I=$2; F=$3; S=$4; P=/tmp/ri_ls_py_$I; C=/tmp/ri_ls_c_$I
rm -rf ${P}_fr ${C}_fr; mkdir -p ${C}_fr
python3 -I $TOOLS/amiga.py data/game_1000.bin data/Disk.1 $P --frames $F --island $I --lives --seed $S \
   --render ${P}_fr --render-every 100 --render-from 100 --record-input ${P}_in.txt > /dev/null
out/ri_headless data/game_1000.bin data/Disk.1 $C --frames $F --island $I --lives --input ${P}_in.txt \
   --render ${C}_fr --render-every 100 --render-from 100 > /dev/null
diff -q ${P}_state.txt ${C}_state.txt > /dev/null && echo "state identical" || echo "STATE DIFFERS"
cmp -s ${P}_chipram.bin ${C}_chipram.bin && echo "chip RAM identical" || echo "RAM DIFFERS"
cmp -s ${P}_executed.bin ${C}_executed.bin && echo "executed-code map identical" || echo "TRACE DIFFERS"
python3 -I -c "
import glob,numpy as np
from PIL import Image
fs=sorted(glob.glob('${P}_fr/*.png'));bad=sum(int(not np.array_equal(np.array(Image.open(f)),np.array(Image.open(f.replace('${P}_fr','${C}_fr').replace('.png','.ppm'))))) for f in fs)
print('%d frames compared, %d differ'%(len(fs),bad))"
