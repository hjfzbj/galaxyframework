# 卡牌图（用户资源 ②，位图白名单之二）

命名：`cards/<pack>/<code>.png`（`code` 取自 `sgs::CardSpec::code`）

例：`cards/standard/sha.png` / `cards/standard/shan.png` / `cards/standard/tao.png`

- 推荐 620 × 870，目标比例 `ratio.card` = 62:87（官方标准版 6.2×8.7cm）。
- **整个目录可以缺失**：缺失时 `CardFrame.qml` 自绘（羊皮纸米白底 + 金描边 +
  类型色顶栏 + 牌名居中靠上 + 花色点数 + 类型名），与卡图同尺寸、零跳动。
- 牌背**不占配额**：`CardBack.qml` 自绘（暗红→深棕渐变 + 金色回纹 + 徽记字）。
- 禁止放 SVG / 序列帧 / 任何"占位用"位图（V3-1 静态检查）。
