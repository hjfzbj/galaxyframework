# 武将图（用户资源 ①，位图白名单之一）

命名：`heroes/<pack>/<base>__<pack>.png`（`hero_id` 的 `@` 转义为 `__`）

| hero_id | 文件 |
|---|---|
| `guanyu@standard` | `heroes/standard/guanyu__standard.png` |
| `guanyu@jxts` | `heroes/jxts/guanyu__jxts.png` |

- 推荐 900 × 1200，目标比例 `ratio.hero` = 3:4；任意源比例由 `SgsArtProvider`
  按 3.4 算法**先裁剪后缩放**归一化，不拉伸、不留边、不裁掉头部。
- **整个目录可以缺失**：缺失时 `HeroSilhouette.qml` 自绘（宣纸米白底 + 暗黑人形剪影 +
  武将名 + 势力字），布局零跳动。禁止放任何"占位用"位图。
- 也可放在外部目录并通过 `SGS_ART_DIR` 指向它（优先级最高，3.4 / V3-7）。
