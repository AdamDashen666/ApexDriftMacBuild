#!/bin/bash
# 打印 Mac 运行时实际生效的 TargetedRHIs，每行一个（如 SF_METAL_SM5）。
# 游戏启动时从这份列表里挑最高的着色器格式（AppleDynamicRHI.cpp），所以包里必须有列表里每一种的着色器。
# 引擎 BaseEngine.ini 默认就列了 SM5 和 SM6，工程里的“+”只是追加；要去掉得写 !TargetedRHIs=ClearArray 或 -TargetedRHIs=…
# 用法：mac-rhis.sh <引擎根（含 Engine/Config）> <工程根（含 Config）>
# 两个根也可以是从 pak 里解出来的目录（Engine/Config/… 和 <项目名>/Config/…）。
SEC='[/Script/MacTargetPlatform.MacTargetSettings]'
for f in "$1/Engine/Config/BaseEngine.ini" "$1/Engine/Config/Apple/BaseAppleEngine.ini" "$1/Engine/Config/Mac/BaseMacEngine.ini" \
         "$2/Config/DefaultEngine.ini" "$1/Engine/Config/Mac/MacEngine.ini" "$2/Config/Mac/MacEngine.ini"; do
  [ -f "$f" ] || continue
  tr -d '\r' < "$f" | awk -v s="$SEC" '/^\[/ { on = ($0 == s); next } on && /^[!+.-]?TargetedRHIs=/'
done | awk '
  {
    op = substr($0, 1, 1); v = $0; sub(/^[^=]*=/, "", v)
    if (op == "!") { n = 0; next }
    if (op == "-") { m = 0; for (i = 1; i <= n; i++) if (a[i] != v) b[++m] = a[i]; n = m; for (i = 1; i <= n; i++) a[i] = b[i]; next }
    if (op == "+") { for (i = 1; i <= n; i++) if (a[i] == v) next; a[++n] = v; next }
    if (op == ".") { a[++n] = v; next }
    n = 1; a[1] = v
  }
  END { for (i = 1; i <= n; i++) print a[i] }'
