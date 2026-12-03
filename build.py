#!/usr/bin/env python3
"""Prepare the native Rainbow Islands build from YOUR OWN copy of the game.

usage: python build.py RainbowIslands_v1.4.1_0012.lha

Steps:
 1. unpack the WHDLoad archive (pure-Python LHA)            -> data/Disk.1
 2. read the main program from the disk image and relocate  -> data/game_1000.bin
 3. translate the 68000 code to C                           -> build/game_recomp.c
Then build with CMake (see README.md). Nothing from the game is shipped with this project:
everything game-specific is produced here, from the archive you supply.
"""
import sys, os, subprocess, hashlib, tempfile, shutil

HERE = os.path.dirname(os.path.abspath(__file__))
T = os.path.join(HERE, 'tools')
EXPECTED = '0d83ed1de6d600c37b51b650b81de89b6a6c3f719a868f9a69b9fd007c65c384'   # game_1000.bin of the v1 disk


def run(*args):
    subprocess.run([sys.executable, '-I'] + list(args), check=True)


def main():
    if len(sys.argv) < 2:
        print(__doc__); sys.exit(1)
    src = os.path.abspath(sys.argv[1])
    data, build = os.path.join(HERE, 'data'), os.path.join(HERE, 'build')
    os.makedirs(data, exist_ok=True); os.makedirs(build, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        if src.lower().endswith('.lha'):
            print('[1/3] unpacking', os.path.basename(src))
            run(os.path.join(T, 'unlha.py'), src, tmp)
            disk = os.path.join(tmp, 'Disk.1')
        else:
            disk = src            # a Disk.1 image given directly
        if not os.path.exists(disk):
            sys.exit('Disk.1 not found in the archive')
        shutil.copyfile(disk, os.path.join(data, 'Disk.1'))
        print('[2/3] extracting and relocating the main program')
        d = open(disk, 'rb').read()
        packed = os.path.join(tmp, 'main_d200.bin')
        open(packed, 'wb').write(d[85 * 512:(85 + 0x1c4) * 512])
        run(os.path.join(T, 'relocate_main.py'), packed, os.path.join(data, 'game_1000.bin'))
    img = os.path.join(data, 'game_1000.bin')
    h = hashlib.sha256(open(img, 'rb').read()).hexdigest()
    if h != EXPECTED:
        print('WARNING: this disk is a different version from the one the coverage map was made for.\n'
              '         The build will still be generated, but untranslated code is more likely.')
    print('[3/3] translating 68000 code to C')
    run(os.path.join(T, 'recomp.py'), img, os.path.join(HERE, 'coverage', 'union_executed.bin'),
        os.path.join(HERE, 'coverage', 'entries.txt'), os.path.join(build, 'game_recomp.c'))
    print('\nDone. Now build:\n  cmake -S . -B out -DCMAKE_BUILD_TYPE=Release\n  cmake --build out --config Release\n'
          'and run rainbow_islands from this folder (it reads data/game_1000.bin and data/Disk.1).')


if __name__ == '__main__':
    main()
