#!/bin/bash
# setup-source.sh: Chromium 159 (nevaoss/chromium at C159_COMMIT) + DEPS + Neva hooks + Chromium toolchains,
# saved as snapshot "src". Stripping .git dirs after hooks keeps the snapshot compact for CI caching.
. /opt/cn/container/lib.sh

export GIT_TERMINAL_PROMPT=0
export DEPOT_TOOLS_UPDATE=0
export CIPD_CACHE_DIR="$W/cipd_cache"
mkdir -p "$CIPD_CACHE_DIR"

[ -d "$DEPOT/.git" ] || git clone -q --depth 1 https://chromium.googlesource.com/chromium/tools/depot_tools.git "$DEPOT"
export PATH="$PATH:$DEPOT"

mkdir -p "$REPO"
if [ "$(cat "$REPO/.cn-commit" 2>/dev/null || true)" != "$C159_COMMIT" ]; then
	log "writing .gclient for $C159_REPO @ $C159_COMMIT"
	cat > "$REPO/.gclient" <<EOF
solutions = [
  {
    "name": "src",
    "url": "${C159_REPO}@${C159_COMMIT}",
    "deps_file": "DEPS",
    "managed": False,
    "custom_deps": {},
    "custom_vars": {
      "checkout_configuration": "small",
      "checkout_pgo_profiles": False,
      "checkout_telemetry_dependencies": False,
      "checkout_js_coverage_modules": False,
      "checkout_clang_tidy": False,
      "checkout_clangd": False,
      "checkout_clang_coverage_tools": False,
      "checkout_gpu_meet_effects": False,
      "checkout_press_benchmarks": False,
      "checkout_openxr": False,
      "skip_wpr_archives_download": True,
    },
  },
]
target_os = ["linux"]
EOF
	cd "$REPO"
	log "disk before gclient sync: $(df -h / | awk 'NR==2{print $4" free of "$2}')"
	gclient sync --no-history --nohooks --jobs="$(nproc)"
	log "disk after gclient sync: $(df -h / | awk 'NR==2{print $4" free of "$2}')"
fi

cd "$REPO"
log "applying IS_NEVA_APPRUNTIME DEPS hooks"
python3 - "$REPO" <<'PY'
import ast, os, subprocess, sys

repo = sys.argv[1]
deps = open(os.path.join(repo, "src/DEPS"), encoding="utf-8").read()
start = deps.index("#@name IS_NEVA_APPRUNTIME")
s_br = deps.index("#@{", start) + 3
e_br = deps.index("#@}", s_br)
block = "[" + deps[s_br:e_br] + "]"
# Strip trailing commas cleanly via ast.literal_eval
hooks = ast.literal_eval(block)
env = dict(os.environ, GIT_AUTHOR_NAME="builder", GIT_AUTHOR_EMAIL="builder@local",
           GIT_COMMITTER_NAME="builder", GIT_COMMITTER_EMAIL="builder@local")
for h in hooks:
    name = h.get("name", "?")
    action = h.get("action", [])
    if not action or any("0013-Remove-libraries-linkage-from-rust-libc.bash" in a for a in action):
        print(f"skip hook: {name}")
        continue
    print(f"run hook: {name}: {' '.join(action)}", flush=True)
    r = subprocess.run(action, cwd=repo, env=env, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout)
        print(r.stderr, file=sys.stderr)
        sys.exit(f"hook failed: {name}")
PY

cd "$SRC"
if [ ! -x "$LLVM/clang" ]; then
	log "clang (Google prebuilt for this revision)"
	python3 tools/clang/scripts/update.py
fi
RUSTC=$SRC/third_party/rust-toolchain/bin/rustc
if [ ! -x "$RUSTC" ]; then
	log "rust (Google prebuilt for this revision)"
	python3 tools/rust/update_rust.py
fi
if [ ! -x buildtools/linux64/gn ]; then
	die "buildtools/linux64/gn missing after gclient sync"
fi
log "host sysroot (amd64) for host tools"
python3 build/linux/sysroot_scripts/install-sysroot.py --arch=amd64

NODE_DIR=third_party/node/linux/node-linux-x64
if [ ! -x "$NODE_DIR/bin/node" ]; then
	log "node $NODE_VERSION"
	rm -rf "$NODE_DIR"; mkdir -p "$NODE_DIR"
	curl -fsSL "https://nodejs.org/dist/$NODE_VERSION/node-$NODE_VERSION-linux-x64.tar.xz" | tar -xJ -C "$NODE_DIR" --strip-components=1
fi

log "lastchange hooks"
python3 build/util/lastchange.py -o build/util/LASTCHANGE
python3 build/util/lastchange.py --minibranch-out build/util/MINIBRANCH || true
python3 build/util/lastchange.py -m GPU_LISTS_VERSION --revision-id-only --header gpu/config/gpu_lists_version.h
python3 build/util/lastchange.py -m SKIA_COMMIT_HASH -s third_party/skia --header skia/ext/skia_commit_hash.h
python3 build/util/lastchange.py -m DAWN_COMMIT_HASH -s third_party/dawn --revision gpu/webgpu/DAWN_VERSION \
	--header gpu/webgpu/dawn_commit_hash.h || true

PGO_NAME=$(cat chrome/build/android-arm32.pgo.txt)
PGO=chrome/build/pgo_profiles/android-arm32.profdata
if [ "$(cat "$PGO.name" 2>/dev/null || true)" != "$PGO_NAME" ]; then
	log "PGO profile $PGO_NAME"
	mkdir -p "$(dirname "$PGO")"
	curl -fsSL "https://storage.googleapis.com/chromium-optimization-profiles/pgo_profiles/$PGO_NAME" -o "$PGO.tmp"
	mv "$PGO.tmp" "$PGO"
	echo "$PGO_NAME" > "$PGO.name"
fi

mkdir -p "$RUST_TARGET_PATH"
for t in x86_64-unknown-linux-gnu armv7-unknown-linux-gnueabi; do
	RUSTC_BOOTSTRAP=1 "$RUSTC" -Z unstable-options --print target-spec-json --target "$t" > "$RUST_TARGET_PATH/$t.json"
done

clang_v=$("$LLVM/clang" --version | head -1)
gn_v=$(buildtools/linux64/gn --version)
rust_v=$("$RUSTC" --version)
node_v=$("$NODE_DIR/bin/node" --version)
log "clang: $clang_v | gn: $gn_v | rustc: $rust_v | node: $node_v | ninja: $(ninja --version)"

echo "$C159_COMMIT" > "$REPO/.cn-commit"

# Drop all .git metadata and CIPD cache so src.tar.zst fits comfortably under CI cache limits.
log "removing .git dirs and cipd cache to shrink snapshot"
rm -rf "$CIPD_CACHE_DIR"
find "$REPO" -name .git -prune -exec rm -rf {} +
find "$DEPOT" -name .git -prune -exec rm -rf {} +
# Also remove unneeded .cipd metadata inside src if any
rm -rf "$REPO/.cipd"

log "sizes: src=$(du -sh "$SRC" | cut -f1) llvm=$(du -sh "$SRC/third_party/llvm-build" | cut -f1) rust=$(du -sh "$SRC/third_party/rust-toolchain" | cut -f1) depot=$(du -sh "$DEPOT" | cut -f1)"
log "disk before snap_save: $(df -h / | awk 'NR==2{print $4" free of "$2}')"

# shellcheck disable=SC2034  # snap_save (lib.sh) reads it
SNAP_TAR_OPTS=(--exclude=c159/src/out)
snap_save src "$W" c159 depot_tools
snap_bytes=$(stat -c %s "$SNAP/src.tar.zst")
log "src.tar.zst bytes=$snap_bytes"
$META set "$SNAP/src.json" commit="$C159_COMMIT" clang="$clang_v" gn="$gn_v" rustc="$rust_v" node="$node_v"
st status=done commit="$C159_COMMIT" clang="$clang_v" src_snapshot_bytes="$snap_bytes"
push_log
