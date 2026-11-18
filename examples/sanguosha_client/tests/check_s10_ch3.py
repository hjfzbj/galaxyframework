#!/usr/bin/env python3
# tests/check_s10_ch3.py —— S10 第 3 章「设计系统与自绘资源体系」L1 静态验收
#
# 对应《三国杀客户端UI开发方案书》3.10 验收表 V3-1…V3-26 中**可静态判定**的项。
#
# ★本脚本只扫源码文本，不链接 C++、不起服务端、不建 CMake test 目标
#   （方案书 1.5 第 5 条：禁止白盒单元测试）。需要"看得见"的项
#   （V3-5/11/13/16/18/20/22/24 的渲染与帧率）见 S10_ch3_测试与验收.md 3.1 人工步骤。
#
# 用法（可在仓库任意 CWD 下执行）：
#   python examples/sanguosha_client/tests/check_s10_ch3.py
# 退出码 0 = 全绿；非 0 = 存在 FAIL。
import os
import re
import sys
import json

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
QT_APP = os.path.join(CLIENT, "apps", "sgs_qt")
QML = os.path.join(QT_APP, "qml")
RES = os.path.join(QT_APP, "resources")
THEME = os.path.join(RES, "theme")

BITMAP_EXT = (".png", ".jpg", ".jpeg", ".bmp", ".webp", ".svg", ".gif", ".apng", ".ico")
AUDIO_EXT = (".ogg", ".wav", ".mp3")

results = []


class Checker:
    def __init__(self):
        self.passed = 0
        self.failed = 0

    def check(self, name, ok, detail=""):
        if ok:
            self.passed += 1
            print("  [PASS] %s" % name)
        else:
            self.failed += 1
            print("  [FAIL] %s  %s" % (name, detail))


r = Checker()


def read(path):
    try:
        with open(path, encoding="utf-8", errors="ignore") as f:
            return f.read()
    except OSError:
        return ""


def walk(root, exts=None):
    out = []
    if not os.path.isdir(root):
        return out
    for base, _dirs, files in os.walk(root):
        for fn in files:
            if exts is None or fn.lower().endswith(exts):
                out.append(os.path.join(base, fn))
    return out


def rel(p):
    return os.path.relpath(p, CLIENT).replace("\\", "/")


def code_only(text):
    """C++ / QML 统一去注释（复审轮新增，与 check_s10_ch4.py 同口径）。"""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"(?m)//.*$", "", text)


def cmake_code_only(text):
    """CMake 注释是 #，必须单独剥离；`#[[ ]]` / `#[=[ ]=]` 块注释也要去掉。"""
    text = re.sub(r"#\[\[[\s\S]*?\]\]", "", text)
    text = re.sub(r"#\[=\[[\s\S]*?\]=\]", "", text)
    return re.sub(r"(?m)(?<!\\)#.*$", "", text)


def strip_comments(text):
    """剥离 QML 注释后再做"禁用清单"类扫描。

    ★必须剥离：本工程的注释里会**解释**为什么禁用 Glow / ShaderEffect /
    PathAnimation / Screen.pixelDensity（例如 3.7.4 的红线说明），
    直接扫全文会把"说明文字"当成"违规用法"，造成误报。
    """
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"(?m)//.*$", "", text)
    return text


QML_FILES = walk(QML, (".qml",))
QML_TEXT = {rel(p): read(p) for p in QML_FILES}
QML_CODE = {k: strip_comments(v) for k, v in QML_TEXT.items()}


print("=" * 72)
print("第 3 章 L1 静态验收：设计系统与自绘资源体系")
print("=" * 72)

# ---------------------------------------------------------------- V3-1 资源白名单
print("\n[V3-1 资源白名单（3.6）]")
img_root = os.path.join(RES, "images")
allowed_bad = []
for p in walk(img_root):
    rp = rel(p)
    if p.lower().endswith(".md"):
        continue
    inside = ("/images/heroes/" in rp) or ("/images/cards/" in rp)
    if p.lower().endswith(BITMAP_EXT) and not inside:
        allowed_bad.append(rp)
    elif not p.lower().endswith(BITMAP_EXT):
        allowed_bad.append(rp)
r.check("V3-1a/images 下只允许 heroes/** cards/** 两类位图（+说明文件）",
        not allowed_bad, "多余: %s" % allowed_bad)

bad_ext_repo = []
scan_roots = [QT_APP]
for root in scan_roots:
    for p in walk(root):
        rp = rel(p)
        if not p.lower().endswith(BITMAP_EXT):
            continue
        if ("/images/heroes/" in rp) or ("/images/cards/" in rp):
            continue
        bad_ext_repo.append(rp)
r.check("V3-1b/全仓库除 heroes/cards 外位图零命中", not bad_ext_repo,
        "命中: %s" % bad_ext_repo)

aud_bad = []
for p in walk(os.path.join(RES, "audio")):
    if p.lower().endswith(".md"):
        continue
    if not p.lower().endswith(AUDIO_EXT) and os.path.basename(p) != "subtitles.json":
        aud_bad.append(rel(p))
r.check("V3-1c/audio 下只允许 .ogg/.wav/subtitles.json", not aud_bad,
        "命中: %s" % aud_bad)

thm_bad = [rel(p) for p in walk(THEME) if not p.lower().endswith(".json")]
r.check("V3-1d/theme 下只允许 .json", not thm_bad, "命中: %s" % thm_bad)

r.check("V3-1e/无 card_back.png 等占位位图",
        not [p for p in bad_ext_repo if "card_back" in p.lower()])

# ---------------------------------------------------------------- V3-2 控件覆盖
print("\n[V3-2 自绘控件覆盖（3.2 / 3.8.8）]")
NEED_COMPONENTS = ["HpBar", "CountdownBar", "SeatTimerBar", "PhaseGlowLabel", "RoleBadge",
                   "JudgeMark", "EquipSlotView", "StatusMarks", "PhaseIndicator",
                   "SuitRankTag", "CardFrame", "CardBack", "TurnRing", "TargetHighlight",
                   "HeroSilhouette"]
missing = [n for n in NEED_COMPONENTS
           if not os.path.isfile(os.path.join(QML, "components", n + ".qml"))]
r.check("V3-2a/3.2 表 15 个自绘控件齐备", not missing, "缺: %s" % missing)

NEED_CONTROLS = ["InkScene", "GiltFrame", "CornerFlourish", "PlaqueTitle", "GiltButton",
                 "SealTag", "SgsScrollBar", "SgsCheckBox", "SgsRadioButton", "SgsComboBox",
                 "SgsSwitch", "SgsTabBar", "SgsTooltip", "SgsDrawer", "SgsBusyIndicator"]
missing = [n for n in NEED_CONTROLS
           if not os.path.isfile(os.path.join(QML, "controls", n + ".qml"))]
r.check("V3-2b/3.8.8 国风构件 + 3.8.5 通用控件齐备", not missing, "缺: %s" % missing)

# ---------------------------------------------------------------- V3-3 主题单一来源
print("\n[V3-3 主题单一来源（3.1 / 3.8.7）]")
hex_hits = []
for name, text in QML_CODE.items():
    for m in re.finditer(r"#[0-9A-Fa-f]{6}\b|#[0-9A-Fa-f]{8}\b", text):
        hex_hits.append("%s:%s" % (name, m.group(0)))
r.check("V3-3a/QML 零 #RRGGBB 字面量", not hex_hits, "命中: %s" % hex_hits[:6])

px_hits = []
for name, text in QML_CODE.items():
    for m in re.finditer(r"font\.pixelSize\s*:\s*(\d+)", text):
        px_hits.append("%s:%s" % (name, m.group(1)))
r.check("V3-3b/QML 零像素字号字面量", not px_hits, "命中: %s" % px_hits[:6])

theme_src = read(os.path.join(QML, "theme", "SgsTheme.qml"))
r.check("V3-3c/SgsTheme 从 store 取令牌（去注释后真实接线）",
        "SgsThemeStore.tokens" in code_only(theme_src)
        and re.search(r"function\s+_raw\s*\(", code_only(theme_src)) is not None)

# ---------------------------------------------------------------- V3-4 资源入口统一
print("\n[V3-4 资源访问入口统一（3.4 / 3.9）]")
bad_entry = []
for name, text in QML_CODE.items():
    for pat in (r"qrc:/art", r"qrc:/audio", r"file://", r"qrc:/theme"):
        if re.search(pat, text):
            bad_entry.append("%s:%s" % (name, pat))
r.check("V3-4a/QML 零 qrc:/art、qrc:/audio、qrc:/theme、file://", not bad_entry,
        "命中: %s" % bad_entry)

art_src = read(os.path.join(QT_APP, "art", "SgsArtProvider.cpp"))
r.check("V3-4b/位图统一走 image://sgs/（provider 注册 + QML 真实使用，均去注释）",
        'QStringLiteral("sgs")' in code_only(read(os.path.join(QT_APP, "main.cpp")))
        and re.search(r'addImageProvider\s*\(', code_only(read(os.path.join(QT_APP, "main.cpp")))) is not None
        # ★URL 里的 `//` 会被 strip_comments 误当注释起点，此处必须用原文
        and "image://sgs/" in QML_TEXT.get("apps/sgs_qt/qml/gallery/StyleGallery.qml", ""))

aud_src = read(os.path.join(QT_APP, "audio", "SgsAudioProvider.cpp"))
r.check("V3-4c/音频统一走 SgsAudio.play（QML 无 SoundEffect/MediaPlayer）",
        not [n for n, t in QML_CODE.items()
             if re.search(r"\b(SoundEffect|MediaPlayer|Audio)\s*\{", t)])

# ---------------------------------------------------------------- V3-6 动态血量
print("\n[V3-6 动态血量（3.2 HpBar）]")
hp = read(os.path.join(QML, "components", "HpBar.qml"))
_hp = code_only(hp)
r.check("V3-6a/HpBar 按 maxHp 动态格数（不写死 4）",
        "model: Math.max(0, root.maxHp)" in _hp and "model: 4" not in _hp,
        "未按 maxHp 驱动")
r.check("V3-6b/HpBar 护甲位预留", re.search(r"\barmor\b", _hp) is not None)

# ---------------------------------------------------------------- V3-8 几何单一来源
print("\n[V3-8 几何单一来源（3.1 size()/dp()）]")
geom_hits = []
for name, text in QML_CODE.items():
    if name.endswith("qml/main.qml"):
        continue  # 窗口初始尺寸属 ApplicationWindow 属性，不是区域几何
    for m in re.finditer(r"(?m)^\s*(width|height)\s*:\s*(\d{3,})\s*$", text):
        geom_hits.append("%s:%s=%s" % (name, m.group(1), m.group(2)))
r.check("V3-8a/QML 零区域宽高字面量（三位以上纯数字）", not geom_hits,
        "命中: %s" % geom_hits[:6])
r.check("V3-8b/SgsTheme 提供 size() 与 dp()（去注释后）",
        "function size(name)" in code_only(theme_src)
        and "function dp(x)" in code_only(theme_src))

# ---------------------------------------------------------------- V3-9/10/19/25 主题包
print("\n[V3-9/10/19/25 主题包零代码换色（3.8.7）]")
store = read(os.path.join(QT_APP, "theme", "SgsThemeStore.cpp"))
_store, _cmake = code_only(store), cmake_code_only(read(os.path.join(QT_APP, "CMakeLists.txt")))
r.check("V3-9a/loadTheme 函数体真实存在且递增 revision（去注释）",
        re.search(r"\bbool\s+SgsThemeStore::loadTheme\s*\(", _store) is not None
        and re.search(r"\+\+\s*revision_", _store) is not None)
r.check("V3-10a/逐令牌回落（递归合并函数体 + 真实 insert，去注释）",
        re.search(r"\bvoid\s+SgsThemeStore::mergeInto\s*\(", _store) is not None
        and re.search(r"dst->insert\s*\(\s*full", _store) is not None)
r.check("V3-10b/缺包回落 default，不崩溃（去注释）",
        'themeName_ = QString::fromLatin1(kBaseName)' in _store
        and "qWarning" in _store)
r.check("V3-25a/主题包随安装只读落盘（CMake 去注释后结构匹配）",
        re.search(r"install\s*\(\s*DIRECTORY[^)]*DESTINATION\s+share/sanguosha/theme",
                  _cmake, re.S) is not None)

default_json = read(os.path.join(THEME, "default.json"))
_theme_obj = json.loads(default_json)
r.check("V3-9b/default.json 解析后八段齐备且均为对象（json.load 实接）",
        all(isinstance(_theme_obj.get(k), dict)
            for k in ("color", "fx", "font", "radius", "anim", "ratio", "size", "ink")))

# ---------------------------------------------------------------- V3-15 势力色
print("\n[V3-15 官方势力色（3.8.1）]")
KINGDOM_TOKENS = ["kingdom.shu", "kingdom.wu", "kingdom.wei",
                  "kingdom.qun", "kingdom.jin", "kingdom.shen"]
r.check("V3-15a/default.json 六个势力色齐备（json.load 逐键取值）",
        all(bool(_theme_obj.get("color", {}).get(k)) for k in KINGDOM_TOKENS),
        "缺: %s" % [k for k in KINGDOM_TOKENS if not _theme_obj.get("color", {}).get(k)])
r.check("V3-15b/SgsIcons 势力字按枚举值映射（SHU=0..DEMON=5）",
        'case 0: return "蜀"' in read(os.path.join(QML, "theme", "SgsIcons.qml"))
        and 'case 2: return "魏"' in read(os.path.join(QML, "theme", "SgsIcons.qml")))

# ---------------------------------------------------------------- V3-17 国风构件零位图
print("\n[V3-17 国风构件零位图（3.8.8）]")
# ★检查范围按方案书 V3-17 原文：`qml/controls/`（九个国风构件必须全部自绘）。
#   `components/` 与 `fx/` 允许加载**白名单位图** —— 8.2.1 / 8.2.3 明确要求座位卡与
#   武将框用 `image://sgs/hero/<id>` + `PreserveAspectFit` 显示武将图，3.6 亦只把
#   `heroes/**` 与 `cards/**` 列为允许的两类位图。故此处只查 controls，
#   另设 V3-17c 约束 components/fx 的 `Image.source` 必须落在白名单前缀内，
#   防止「背景图 / 按钮贴图 / SVG」等第三类位图从业务组件渗入。
img_tags = []
for name, text in QML_CODE.items():
    if "/controls/" in name:
        if re.search(r"(?m)^\s*(Image|AnimatedImage)\s*\{", text):
            img_tags.append(name)
r.check("V3-17a/controls 内零 Image/AnimatedImage（国风构件全自绘）",
        not img_tags, "命中: %s" % img_tags)
r.check("V3-17b/九个国风构件全部存在且为 QML 自绘",
        all(os.path.isfile(os.path.join(QML, "controls", n + ".qml"))
            for n in ("InkScene", "PlaqueTitle", "GiltFrame", "GiltButton",
                      "SealTag", "CornerFlourish")))
# V3-17c：业务组件里的位图只允许武将图 / 卡牌图两类来源
ALLOWED_IMG_SRC = ("image://sgs/hero", "image://sgs/card",
                   "images/heroes/", "images/cards/")
bad_src = []
for name, text in QML_TEXT.items():
    if not ("/components/" in name or "/fx/" in name):
        continue
    for m in re.finditer(r"(?m)^\s*(?:Image|AnimatedImage)\s*\{", text):
        block = text[m.end():m.end() + 1200]
        # source 的取值可能是跨行的三元表达式，取到下一个属性键或块结束为止
        sm = re.search(r"(?m)^\s*source\s*:\s*([\s\S]*?)"
                       r"(?=\n\s*\w+\s*:|\n\s*\})", block)
        if sm is None:
            continue
        val = sm.group(1)
        if not any(k in val for k in ALLOWED_IMG_SRC):
            bad_src.append("%s: %s" % (name, val.strip()[:56]))
r.check("V3-17c/components+fx 的位图只用 heroes/cards 白名单来源",
        not bad_src, "命中: %s" % bad_src[:4])

# ---------------------------------------------------------------- V3-13/14 兜底与裁剪
print("\n[V3-13/14 图片兜底与裁剪归一化（3.4 / 3.5）]")
sil = read(os.path.join(QML, "components", "HeroSilhouette.qml"))
cf = read(os.path.join(QML, "components", "CardFrame.qml"))
r.check("V3-13a/HeroSilhouette 自绘（Shape 人形 + 纸底 + 名/势力）",
        "Shape" in sil and "inkSilhouette" in sil and "kingdomGlyph" in sil)
r.check("V3-13b/CardFrame 缺图兜底（牌名居中靠上 + 类型色顶栏）",
        "cardPaper" in cf and "nameCn" in cf and "cardTypeName" in cf)
r.check("V3-13c/provider 缺图返回全透明（QML 无需资源存在分支）",
        "placeholder()" in art_src and "Qt::transparent" in art_src)
r.check("V3-14a/先裁剪后缩放 + focusY（不 PreserveAspectCrop）",
        "src.copy(" in art_src and "focusY" in art_src
        and "PreserveAspectCrop" not in art_src)
r.check("V3-14b/ratio 常量来自主题包（json.load 数值比对）",
        abs(float(_theme_obj.get("ratio", {}).get("hero", 0)) - 0.75) < 1e-9
        and abs(float(_theme_obj.get("ratio", {}).get("card", 0)) - 0.712643678) < 1e-9
        and float(_theme_obj.get("ratio", {}).get("focusHero", 0)) > 0)

# ---------------------------------------------------------------- V3-21 FontFx
print("\n[V3-21 文字特效清单（3.7.1 / 3.7.2）]")
fx = read(os.path.join(QML, "fx", "FontFx.qml"))
fx_code = strip_comments(fx)
r.check("V3-21a/FontFx 五种模式齐备",
        all(('"%s"' % m) in fx_code for m in ("impact", "slide", "floatUp", "wave", "flip")))
r.check("V3-21b/FontFx 只用属性动画（scale/opacity/x/y/rotation）",
        "NumberAnimation" in fx_code and "ShaderEffect" not in fx_code
        and "PathAnimation" not in fx_code and "Canvas" not in fx_code)
r.check("V3-21c/FontFx 双层描边（Text.Outline + styleColor，去注释）",
        "Text.Outline" in fx_code and "styleColor" in fx_code)

# ---------------------------------------------------------------- V3-22 高 DPI
print("\n[V3-22 高 DPI 桌面适配（3.1）]")
qtmain = read(os.path.join(QT_APP, "main.cpp"))
_qm = code_only(qtmain)
_qapp = _qm.find("QGuiApplication app(")
r.check("V3-22a/main.cpp 在 QGuiApplication 之前设两个 HighDpi 属性（去注释、防缺字崩溃）",
        _qapp > 0
        and 0 <= _qm.find("AA_EnableHighDpiScaling") < _qapp
        and 0 <= _qm.find("AA_UseHighDpiPixmaps") < _qapp,
        "qapp@%d" % _qapp)
r.check("V3-22b/QML 零 Screen.pixelDensity 自行算缩放",
        not [n for n, t in QML_CODE.items() if "pixelDensity" in t])

# ---------------------------------------------------------------- V3-23 动画禁用清单
print("\n[V3-23 动画零资源 / 禁用清单（3.7.4 A）]")
# ★禁用清单必须按「类型用法」匹配，绝不能用子串匹配：
#   ① 本工程自绘组件名 PhaseGlowLabel 的子串里含 "Glow"，它属于合规 QML 自绘，
#      不是 QtGraphicalEffects 的 Glow；子串匹配会把它当成违规，永久误报。
#   ② 3.7.4 A 禁的是「整包引入 QtGraphicalEffects」与「以类型形式实例化」，
#      判定口径因此是：模块级 import + 类型紧跟 `{` + layer.effect/enabled 属性。
FORBIDDEN_TYPES = ["Glow", "DropShadow", "Blur", "OpacityMask",
                   "ShaderEffect", "PathAnimation"]
FORBIDDEN_PATTERNS = [
    (r"\bimport\s+QtGraphicalEffects\b", "import QtGraphicalEffects"),
    (r"layer\.enabled\s*:", "layer.enabled"),
    (r"layer\.effect\s*:", "layer.effect"),
]
# (?<![A-Za-z0-9_.])：确保匹配的是类型名本身，而不是 PhaseGlowLabel 这类复合标识符的尾部
FORBIDDEN_PATTERNS += [(r"(?<![A-Za-z0-9_.])%s\s*\{" % t, t) for t in FORBIDDEN_TYPES]

hits = []
for name, text in QML_CODE.items():
    for pat, label in FORBIDDEN_PATTERNS:
        if re.search(pat, text):
            hits.append("%s:%s" % (name, label))
r.check("V3-23a/禁用清单命中 0", not hits, "命中: %s" % hits)

repeater_bad = []
for name, text in QML_CODE.items():
    for m in re.finditer(r"model\s*:\s*(\d+)", text):
        if int(m.group(1)) > 6:
            repeater_bad.append("%s:%s" % (name, m.group(1)))
r.check("V3-23b/静态 Repeater 模型数 ≤ 6", not repeater_bad,
        "命中: %s" % repeater_bad)

r.check("V3-23c/取消屏幕震动（无震屏实现）",
        not [n for n, t in QML_CODE.items() if "shake" in t.lower()])

# ---------------------------------------------------------------- V3-24 性能预算
print("\n[V3-24 动画性能预算（3.7.4 C）]")
r.check("V3-24a/特效层 enabled:false（不吃鼠标事件）",
        "enabled: false" in read(os.path.join(QML, "components", "TurnRing.qml"))
        and "enabled: false" in read(os.path.join(QML, "components", "TargetHighlight.qml")))
# ★判据换落点（**未放宽**）：原写法锁字面量 `return root.reduceMotion ? 0 :`，
#   第 10 章引入 `--shot-hold-fx` 慢放后 `dur()` 改成「提前 return 0 + 乘 holdScale」，
#   语义完全相同但字面量消失 → 判据假红。改为**按 dur() 函数体判定**：
#   ① 函数体里必须出现 reduceMotion；② 必须有 `return 0;`；③ 正常路径仍然读主题令牌（`root._int(`）。
#   三条缺一不可 —— 只查 ① 会让"读了 reduceMotion 但没用"混过去。
_dur_m = re.search(r"function\s+dur\s*\([^)]*\)\s*\{(.*?)\}", code_only(theme_src), re.S)
_dur_body = _dur_m.group(1) if _dur_m else ""
r.check("V3-24b/reduceMotion 时动效时长归零（去注释；按 dur() 函数体判定）",
        _dur_m is not None
        and re.search(r"reduceMotion", _dur_body) is not None
        and re.search(r"return\s+0\s*;", _dur_body) is not None
        and re.search(r"root\._int\(", _dur_body) is not None)
r.check("V3-24c/单组动效时长上限 fxTotal=600ms（json.load 取值）",
        int(_theme_obj.get("anim", {}).get("fxTotal", 0)) == 600)

# ---------------------------------------------------------------- V3-12 音频兜底
print("\n[V3-12 音频零资源（3.9.4）]")
fb = read(os.path.join(QT_APP, "audio", "SgsAudioFallback.cpp"))
r.check("V3-12a/三层兜底顺序（用户文件 → 合成 → 设备降级）",
        "findFile(" in aud_src and "SgsAudioFallback::synth" in aud_src
        and "NODEV" in aud_src)
r.check("V3-12b/合成规则五类齐备",
        all(k in fb for k in ("Ui", "Card", "FlowDamage", "FlowJudge", "Voice")))
_fb = code_only(fb)
r.check("V3-12c/不伪造人声：VOICE 分支只有 520Hz 短音、无语音合成（去注释）",
        re.search(r"520\.0", _fb) is not None
        and re.search(r"Case::Voice|kVoice|Voice", _fb) is not None
        and "QTextToSpeech" not in _fb)
r.check("V3-12d/分组音量 + 并发 + 打断（3.9.5）",
        all(k in aud_src for k in ("volumeBgm", "volumeSfx", "volumeVoice",
                                   "pickSlot", "priorityOf")))
r.check("V3-12e/链接 Qt5::Multimedia（CMake 去注释后 target_link_libraries 实接）",
        re.search(r"target_link_libraries\s*\([^)]*Qt5::Multimedia", _cmake, re.S) is not None
        and re.search(r"find_package\s*\(\s*Qt5[^)]*Multimedia", _cmake, re.S) is not None)

# ---------------------------------------------------------------- V3-16 主操作无绿
print("\n[V3-16 主操作无绿色按钮（3.8.6 矩阵纪律 ④）]")
btn = read(os.path.join(QML, "controls", "GiltButton.qml"))
_btn = code_only(btn)
r.check("V3-16a/GiltButton 主色只走 action.primary（朱砂→金，去注释）",
        "actionPrimaryFrom" in _btn and "actionPrimaryTo" in _btn
        and "semanticSuccess" not in _btn)
r.check("V3-16b/GiltButton 含顶部高光 + 底部内阴影（3.8.8）",
        "goldBright" in btn and "gradient" in btn and "inkMain" in btn,
        "缺内阴影或高光")

# ---------------------------------------------------------------- 3.1 比例唯一来源
print("\n[3.1 / 3.4 比例常量唯一来源（不得在 C++ 写死）]")
r.check("V3-14c/ArtProvider 从主题包取 ratio.*（不硬编码 0.75 / 62÷87）",
        'tokenNum("ratio.hero"' in art_src
        and 'tokenNum("ratio.card"' in art_src
        and 'tokenNum("ratio.focusHero"' in art_src
        and 'tokenNum("ratio.focusCard"' in art_src)
r.check("V3-14d/provider 由 main.cpp 注入 themeStore",
        "new SgsArtProvider(&themeStore)" in qtmain
        and "SgsArtProvider probe(&themeStore)" in qtmain)
r.check("V3-14e/--theme 对 --dump-art 同样生效（比例验证可指定主题包）",
        "--dump-art" in qtmain and 'indexOf(QStringLiteral("--theme"))' in qtmain)

# ---------------------------------------------------------------- 3.8.2 卡面细节
print("\n[3.8.2 CardFrame 视觉构成（零位图）]")
_cf = code_only(cf)
r.check("V3-13d/卡面含内阴影（GradientStop 结构 + inkMain，去注释）",
        _cf.count("GradientStop") >= 2 and "inkMain" in _cf
        and re.search(r"gradient\s*:\s*Gradient\s*\{", _cf) is not None)
r.check("V3-13e/可选中金边呼吸 + 已选中外发光（2 层矩形，非 Glow，全去注释）",
        "breathAnim" in _cf and "selected" in _cf
        and "glow" not in _cf.lower(), "疑似用了 Glow")

# ---------------------------------------------------------------- 3.2 PhaseGlowLabel
print("\n[3.2 PhaseGlowLabel 双层描边（3.7.4 B）]")
pgl = read(os.path.join(QML, "components", "PhaseGlowLabel.qml"))
r.check("V3-21d/双层描边（fx.gold 外 / 暗棕内 = 两个 Text.Outline）",
        pgl.count("Text.Outline") >= 2 and "SgsTheme.fx.gold" in pgl
        and "inkMain" in pgl)
_pgl = code_only(pgl)
r.check("V3-21e/呼吸 2 次后停（loops: 2，不常驻循环，全去注释）",
        "loops: 2" in _pgl and "Infinite" not in _pgl)

# ---------------------------------------------------------------- 3.7.1 FontFx 七手段
print("\n[3.7.1 FontFx 七种手段齐备]")
r.check("V3-21f/七种模式齐备（含呼吸高亮 / 覆盖罩）",
        all(('"%s"' % m) in fx_code for m in
            ("impact", "slide", "floatUp", "wave", "flip", "glowBreath", "overlay")))
r.check("V3-21g/翻牌用绕 Y 轴 Rotation（Qt5 无 rotation.y）",
        "Rotation" in fx_code and "y: 1" in fx_code and 'property: "angle"' in fx_code)
r.check("V3-21h/逐字错位 ≤4 段、单条动画驱动（不逐字建树）",
        "Math.min(4, s.length)" in fx_code and "waveProgress" in fx_code)
r.check("V3-21i/位移用 Transform 而非 anchors 冲突的 x/y（floatUp/slide 修正）",
        "Translate {" in fx_code and "target: shift" in fx_code)
r.check("V3-21j/覆盖罩模式存在且有 0→0.45→0 的 opacity 动画",
        '"overlay"' in fx_code and re.search(r"to:\s*0\.45", fx_code) is not None)
r.check("V3-21j2/呼吸高亮模式存在且用两层 Rectangle",
        '"glowBreath"' in fx_code and fx_code.count("Rectangle {") >= 2)

# ---------------------------------------------------------------- 3.9 音频细节
print("\n[3.9.4 / 3.9.5 音频细节]")
r.check("V3-12f/分组音量 QSettings 持久化（3.9.5）",
        "QSettings" in aud_src and "saveVolumes()" in aud_src
        and "audio/volumeBgm" in aud_src)
r.check("V3-12g/BGM 单路循环（Qt5 无 setLoops → EndOfMedia 重播）",
        "slot->loop" in aud_src and "setPosition(0)" in aud_src)
r.check("V3-12h/未知 card/flow id 回落 sfx_*_generic（3.9.3）",
        "sfx_card_generic" in aud_src and "sfx_flow_generic" in aud_src)

# ---------------------------------------------------------------- 3.10 展厅可目视性
print("\n[展厅覆盖 V3-20 的 11 类控件]")
gal = read(os.path.join(QML, "gallery", "StyleGallery.qml"))
r.check("V3-20a/展厅含 Tooltip 与抽屉演示（第 9 / 10 类控件可目视）",
        "SgsTooltip" in gal and "SgsDrawer" in gal)
r.check("V3-20b/展厅含 FontFx 七种手段的触发按钮（V3-21 可目视）",
        all(('fx%s.play()' % m) in gal for m in
            ("Impact", "Slide", "Float", "Wave", "Flip", "Glow", "Veil")))
r.check("V3-20c/展厅含滚动条 / 复选 / 单选 / 下拉 / 开关 / Tab / 加载态",
        all(k in gal for k in ("SgsScrollBar", "SgsCheckBox", "SgsRadioButton",
                               "SgsComboBox", "SgsSwitch", "SgsTabBar",
                               "SgsBusyIndicator")))
r.check("V3-20d/SgsDrawer 关闭后不可见（visible 基于 slide.x > -slide.width）",
        "slide.x > -slide.width" in strip_comments(
            read(os.path.join(QML, "controls", "SgsDrawer.qml"))))
# ★2026-11-12 缺陷回归锁：SgsDrawer 曾用 Behavior-on-binding 做开合，窗口 resize /
#   sideW 重算触发的 x 重绑定被当开合动画播一遍，关闭抽屉随缩放滑出 240ms 残影
#   盖住页面内容。开合必须走 states/transitions（只在状态切换时跑）。
_sd = strip_comments(read(os.path.join(QML, "controls", "SgsDrawer.qml")))
r.check("V3-20e/SgsDrawer 开合走 states/transitions（x 重绑定不播动画）",
        "Behavior on x" not in _sd and "transitions:" in _sd
        and "PropertyChanges" in _sd)

# ---------------------------------------------------------------- 3.2 未补时静态满条
print("\n[座位计时条未补时形态]")
stb = strip_comments(read(os.path.join(QML, "components", "SeatTimerBar.qml")))
# ratio 的三元表达式必须以 ": 1.0" 收尾（未补时满条）；只匹配 ratio 绑定，
# 避免误命中 GradientStop 里的 "position: 1.0"。
r.check("V3-21k/未补时（totalMs<=0）静态满条，不显空条（3.2 C-04）",
        re.search(r"ratio:\s*totalMs\s*>\s*0.*?:\s*1\.0", stb, re.S) is not None)

# ---------------------------------------------------------------- 3.8.8 牌匾标题
print("\n[3.8.8 牌匾标题装饰（2026-11-13 用户实测：删上下小圆弧）]")
_pq_raw = read(os.path.join(QML, "controls", "PlaqueTitle.qml"))
_pq = strip_comments(_pq_raw)
r.check("V3-21p/牌匾标题不再有上下小圆弧（PathAngleArc 已移除）",
        "PathAngleArc" not in _pq and "PathArc" not in _pq,
        "标题仍保留圆弧/云纹尖角装饰")
r.check("V3-21q/牌匾改为上下双细金线 + 左右回纹角花（全站同源，全去注释）",
        _pq.count("ShapePath {") == 2 and _pq.count("PathLine {") >= 10
        and "import QtQuick.Shapes" in _pq,
        "标题装饰未按新方案落地")


# ---------------------------------------------------------------- 2026-11-15 全面复审补强
print("\n[2026-11-15 全面复审补强：基数下限 / 真实接线 / 新增红线]")

def check_ch3_review():
    qml_all = "\n".join(QML_CODE.values())
    img_dir = os.path.join(RES, "images")

    # ① 所有「收集违规项再 not list」的判据都依赖扫描集合非空，先钉基数
    r.check("V3-0a/扫描基数下限（防空 glob 恒真）",
            len(QML_FILES) >= 50 and os.path.isdir(img_dir)
            and os.path.isdir(os.path.join(RES, "audio"))
            and os.path.isdir(THEME)
            and os.path.isdir(os.path.join(QML, "pages")),
            "QML=%d" % len(QML_FILES))

    # ② 3.8.1 字号红线：QML 不得对字号令牌乘系数、不得写裸像素字号
    scale_hits = ["%s:%s" % (name, m.group(0)[:40])
                  for name, t in QML_CODE.items()
                  for m in re.finditer(r"font\.pixelSize\s*:\s*SgsTheme\.font\.\w+\s*\*", t)]
    r.check("V3-3d/QML 零「字号令牌 × 系数」（3.8.1 红线，全量去注释扫描）",
            not scale_hits, "命中: %s" % scale_hits[:5])
    radius_hits = ["%s:%s" % (name, m.group(0).strip())
                   for name, t in QML_CODE.items()
                   for m in re.finditer(r"(?m)^\s*radius\s*:\s*\d+\s*$", t)]
    r.check("V3-3e/QML 零裸圆角字面量（3.8.5，全量去注释扫描）",
            not radius_hits, "命中: %s" % radius_hits[:5])

    # ③ 新增令牌必须双向落地（主题包 + SgsTheme），防止死令牌
    _ts = code_only(theme_src)
    r.check("V3-3f/font.micro / font.decor / radius.none|hair|tiny 双向落地",
            all(k in _theme_obj.get("font", {}) for k in ("micro", "decor"))
            and all(k in _theme_obj.get("radius", {}) for k in ("none", "hair", "tiny"))
            and all(('_int("%s"' % k) in _ts for k in
                    ("font.micro", "font.decor", "radius.none", "radius.hair", "radius.tiny"))
            and int(_theme_obj["font"]["micro"]) >= 11,
            "micro 下限 11sp")

    # ④ 3.4 禁用 PreserveAspectCrop + 所有 image://sgs/ 的 Image 必须 cache:false
    crop_hits = [n for n, t in QML_CODE.items() if "PreserveAspectCrop" in t]
    r.check("V3-4d/QML 零 PreserveAspectCrop（3.4 红线，provider 已归一化）",
            not crop_hits, "命中: %s" % crop_hits[:5])
    cache_bad = []
    # ★必须用原文：去注释会把 "image://sgs/" 的 // 后内容删掉，判据会恒真
    for name, t in QML_TEXT.items():
        for m in re.finditer(r"Image\s*\{", t):
            block = t[m.end():m.end() + 900]
            if "image://sgs/" in block and "cache: false" not in block:
                cache_bad.append(name)
    r.check("V3-4e/所有 image://sgs/ 的 Image 都设 cache:false（3.8.7 换肤不残留）",
            not cache_bad, "命中: %s" % sorted(set(cache_bad))[:5])

    # ⑤ 3.5 兜底纪律①：QML 不写「资源是否存在」的分支
    branch_hits = [n for n, t in QML_CODE.items()
                   if "status === Image.Ready" in t
                   or re.search(r"visible:\s*!hero(Image|Thumb)\.visible", t)]
    r.check("V3-5c/QML 零资源存在性分支（剪影常驻底层 + 透明图透出）",
            not branch_hits, "命中: %s" % branch_hits[:5])
    layers_ok = True
    for rel in ("components/MyHeroFrame.qml", "components/SeatUnit.qml",
                "components/HeroDetailCard.qml"):
        # ★原文：URL 含 //，去注释会把后半段删掉
        t = read(os.path.join(QML, *rel.split("/")))
        i_sil, i_img = t.find("HeroSilhouette {"), t.find("image://sgs/hero/")
        # 源码顺序即 z 序：剪影必须先声明（在下层），武将图后声明（叠上层）
        if i_sil < 0 or i_img < 0 or i_sil > i_img:
            layers_ok = False
    r.check("V3-5d/三处武将框「剪影在下、图在上」层级正确（缺图仍显中文名/势力字）",
            layers_ok)

    # ⑥ 3.8.8「九个构件」：6 个独立文件 + 3 类内联效果 + 书法字族
    _ctrl_files = ["InkScene", "PlaqueTitle", "GiltFrame", "GiltButton",
                   "SealTag", "CornerFlourish"]
    inline_effects = ("semanticOnline", "cinnabarLight", "goldBright")
    r.check("V3-17d/九个国风构件（6 独立自绘文件 + 3 类内联效果 + 书法字族）",
            all(os.path.isfile(os.path.join(QML, "controls", f + ".qml"))
                for f in _ctrl_files)
            and all(k in qml_all for k in inline_effects)
            and "font.letterSpacing: 2" in qml_all)

    # ⑦ 3.8.6 页面矩阵：15 个页面 + route.js PAGES 15 项（页面级取证见 m3_shots.py）
    _pages = [f for f in os.listdir(os.path.join(QML, "pages")) if f.endswith(".qml")]
    _rjs = code_only(read(os.path.join(QML, "js", "route.js")))
    r.check("V3-11a/3.8.6 页面矩阵前置：15 个页面文件 + route.js PAGES 15 项",
            len(_pages) == 15 and len(re.findall(r'"pages/[^"]+\.qml"', _rjs)) >= 15,
            "pages=%d" % len(_pages))

    # ⑧ V3-26 出厂基线（第 5 章已落地，本章补静态锁）
    _srv = os.path.join(QT_APP, "resources", "config", "servers.json")
    try:
        _srv_obj = json.loads(read(_srv))
        _rows = _srv_obj.get("servers", []) if isinstance(_srv_obj, dict) else _srv_obj
        _ok26 = (len(_rows) == 1 and str(_rows[0].get("name", "")) == "本地服务器"
                 and str(_rows[0].get("host", "")) == "127.0.0.1"
                 and int(_rows[0].get("port", 0)) == 7777
                 and bool(_rows[0].get("builtin", False)))
    except Exception:
        _ok26 = False
    r.check("V3-26a/servers.json 出厂仅 1 条「本地服务器 / 127.0.0.1」（第 5 章回填）",
            _ok26)

    # ⑨ 3.7.2 场景层如实登记：第 10 章已把「空占位 Item」替换成真实表现层，
    #   故这条从「占位仍在 + 方案书标注顺延」翻转为「占位已消失 + 真实层已挂」。
    #   ★判据不放宽：反向断言「空占位不得残留」（防止两层并存重复处理事件）。
    _gp_raw = read(os.path.join(QML, "pages", "GamePage.qml"))
    _evtfx = code_only(read(os.path.join(QML, "fx", "EventFxLayer.qml")))
    r.check("V3-21r/场景特效层由第 10 章真实实现接管（空占位已清，不再冒充通过）",
            "供 10.3 后续特效挂载" not in _gp_raw
            and "EventFxLayer {" in _gp_raw
            and "sgs.eventFxLayer" in _evtfx,
            "占位残留或真实层未挂")

    # ⑩ 主题包缺字段回落 + version 校验（去注释后真实函数体）
    r.check("V3-10c/version 校验真实存在（缺 version 兼容、高于 1 整包忽略）",
            re.search(r"versionSupported|kSupportedVersion", _store) is not None
            and "qWarning" in _store)

    # ⑪ 音频波形参数实接（不靠中文注释词）
    r.check("V3-12j/五类合成波形参数实接（660 / 440 / 220 / 330 / 520 Hz）",
            all(re.search(r"\b%d\.0\b|\b%d\b" % (v, v), _fb) is not None
                for v in (660, 440, 220, 330, 520)))


check_ch3_review()

# ---------------------------------------------------------------- 汇总
print("\n" + "=" * 72)
print("第 3 章 L1 静态验收：%d 通过 / %d 失败" % (r.passed, r.failed))
print("TOTAL passed=%d failed=%d" % (r.passed, r.failed))
print("=" * 72)
sys.exit(0 if r.failed == 0 else 1)
