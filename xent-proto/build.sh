#!/usr/bin/env bash
# 构建 Luma 的 Xent(Fluxent) 原型。
# 依赖: git, xmake(3.1+), C23 gcc（如 MSYS2 ucrt64）。
# 用法: XSDK="C:\\msys64\\ucrt64" bash xent-proto/build.sh [workdir]
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${1:-$HOME/.cache/luma-xent/fluxent}"
XSDK="${XSDK:-C:\\msys64\\ucrt64}"
XMAKE="${XMAKE:-xmake}"

if [ ! -d "$WORK/.git" ]; then
  mkdir -p "$(dirname "$WORK")"
  git clone --depth 1 --branch v0.3.3 https://github.com/Project-Xent/fluxent.git "$WORK"
fi
cd "$WORK"
git fetch --depth 1 origin tag v0.3.3 2>/dev/null || true
git checkout -q v0.3.3 2>/dev/null || true

# 补丁 1+3：放宽 GCC15 C23 严格性；去掉 GNU ld 不支持的 --icf=safe
python - "$WORK/xmake.lua" <<'PY'
import sys
p = sys.argv[1]
s = open(p, encoding='utf-8').read()
if '-Wno-error=incompatible-pointer-types' not in s:
    s = s.replace('set_warnings("all")',
        'set_warnings("all")\nadd_cflags("-Wno-error=incompatible-pointer-types", "-Wno-error=implicit-function-declaration", "-Wno-error=int-conversion", { force = true })', 1)
s = s.replace(', "-Wl,--icf=safe"', '')
open(p, 'w', encoding='utf-8').write(s)
print('patched xmake.lua (cflags/ld)')
PY

# 拷入原型源码
rm -rf examples/luma_proto && mkdir -p examples/luma_proto
cp "$HERE"/src/* examples/luma_proto/
# 图标 + 版本资源放到工程根（rc 里引用 app.ico，windres cwd=工程根）
cp "$HERE"/assets/app.ico "$WORK/app.ico"
cp "$HERE"/assets/luma.rc "$WORK/luma.rc"

# 注册构建目标
python - "$WORK/xmake.lua" <<'PY'
import sys
p = sys.argv[1]
s = open(p, encoding='utf-8').read()
if 'target("luma_proto")' not in s:
    tgt = '''target("luma_proto")
    set_kind("binary")
    add_deps("fluxent")
    add_includedirs("include")
    add_includedirs("examples/luma_proto")
    add_files("examples/luma_proto/**.c", "luma.rc")
    add_syslinks("dxva2", "dwmapi", "shell32", "gdiplus", "ole32", "oleaut32", "user32", "gdi32")
    if is_plat("mingw") then
        add_ldflags("-Wl,--subsystem,windows", "-Wl,--gc-sections", { force = true })
    end
target_end()

'''
    s = s.replace('target("bench_fx_release")', tgt + 'target("bench_fx_release")', 1)
    open(p, 'w', encoding='utf-8').write(s)
    print('added target luma_proto')
PY

"$XMAKE" f -p mingw -a x86_64 -m release --sdk="$XSDK" -y
"$XMAKE" -y luma_proto
echo "built: $WORK/build/mingw/x86_64/release/luma_proto.exe"
