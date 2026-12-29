# Function order (patch 0088)

`orderfile/webos-arm.order.zst` lists the functions the linker places first. It is recorded from the real browser:

1. `nm`/`readelf` the unstripped `chrome` of a build: `readelf -sW chrome | awk '$4=="FUNC"{print $2,$3,$5,$8}' | sort | zstd > chrome.func.zst`.
2. `python3 entries.py chrome.func.zst TEXT_START TEXT_SIZE` (from `readelf -SW`) writes `entries.bin` (function addresses) and `syms.pkl`.
3. Build `cov.c` with the webOS SDK: `arm-webos-linux-gnueabi-gcc -O2 -marm -shared -fPIC -o cov.so cov.c -ldl -lpthread`.
4. Run the **same** build (stripped is fine) in the webOS test container with `LD_PRELOAD=cov.so COV_ENTRIES=entries.bin COV_DIR=<folder>`
   and at least 2 GB of memory, and use it: New Tab, settings, sites, video. Every function traps once, on its first call; each process writes `cov.<pid>`.
5. `python3 mkorder.py <folder with one sub-folder per run>` writes `webos-arm.order`; compress it with `zstd -19`.

Profiling only: `cov.so` never ships. An old list keeps working with newer code, it only covers less of it. The list has every name
of a function: the linker merges identical functions, and which ones depends on the compiler settings. A function missing
from the list lies alone somewhere in the program, and the kernel maps 64 KB around it. The shipped
list also has the functions Chromium's Android arm32 PGO profile marks as used, for the GPU code the container can't run.
