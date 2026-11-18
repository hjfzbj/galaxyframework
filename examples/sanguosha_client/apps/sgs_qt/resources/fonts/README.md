# 字体（用户资源 ④）

命名：`*.ttf` / `*.otf`，推荐内嵌一款中文书法字族供 `font.calligraphy`（牌匾与书法大字）使用。

- **整个目录可以缺失**：`font.calligraphy` 回落系统中文字体 + 加粗 + 字距 +2，
  不出现方框乱码（V11-6）。
- `SgsTheme` 不写死字体族名；内嵌字体由 `QFontDatabase::addApplicationFont` 在
  `main.cpp` 注册（本目录有字体时自动注册，无则跳过）。
