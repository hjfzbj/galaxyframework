#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""test_s5_4b_advanced —— 兼容 shim（2026-11-16 补立）

★背景：S5 分批脚本（test_s5_1_data … test_s5_6_reform）已在提交 `0453b47f`
  「s5 fix pass」并入 `test_s5_all.py`（源码内嵌于 `_BATCH_SRC`，独立文件删除），
  但 `test_s6_ai.py` 仍 `import test_s5_4b_advanced as T` 取线协议助手
  （encode_frame / parse_fields / Conn / do_register_login / MSG_* …），
  自该提交起 s6 无法启动（ModuleNotFoundError）。

★本 shim 的唯一职责：从 `test_s5_all._BATCH_SRC["s5_4b"]` 执行出同名助手并导出，
  **不复制第二份源码**——单一来源仍是 test_s5_all 的内嵌批次源，杜绝两份拷贝漂移。
  不触碰 Report/Server 运行入口（batch_main_s5_4b 不会被调用）。
"""
import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

import test_s5_all as _all  # noqa: E402

_ns = {
    "__name__": "test_s5_4b_advanced",
    "__file__": os.path.join(_HERE, "test_s5_4b_advanced.py"),
}
_src = _all._BATCH_SRC["s5_4b"]
exec(compile(_src, "<test_s5_4b_advanced:shim>", "exec"), _ns)

# 导出全部非下划线/非双下划线符号（助手、常量、类）
for _k, _v in list(_ns.items()):
    if _k.startswith("__"):
        continue
    globals()[_k] = _v

__all__ = [k for k in globals() if not k.startswith("_")]
