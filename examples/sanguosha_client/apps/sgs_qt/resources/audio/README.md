# 音频（用户资源 ③，不受位图白名单限制，但同样"缺失即兜底"）

```
audio/
├── bgm/bgm_<场景>.ogg                 长音频、循环；同一时刻仅 1 路
├── sfx/sfx_<域>_<动作>.ogg            短音效 ≤1.5s；最多 3 路并发
├── voice/<heroId>/<heroId>__<clipId>_<nn>.ogg   武将台词；clipId = skill_<id>/death/win/enter
└── subtitles.json                     { "<audioId>": "中文台词" }，可选
```

- 格式：44.1kHz；`.ogg` 优先、`.wav` 兼容。
- **整个目录可以缺失**：`SgsAudioFallback` 程序合成默认音
  （UI 点击 正弦 660Hz/60ms、出牌 三角 440Hz/120ms、伤害 锯齿 220Hz/180ms、
  判定 正弦 330·880Hz/150ms、语音占位 520Hz×2/100ms、BGM 静默），
  单声道 44.1kHz/16bit、指数衰减包络、峰值 −18 dBFS。
- ★不得伪造人声：VOICE 类缺失时只给提示音 + 中文文字字幕。
- 不得因缺音频崩溃、白屏、阻塞 Ask 或弹"音频加载失败"框（3.5 / V3-12）。
