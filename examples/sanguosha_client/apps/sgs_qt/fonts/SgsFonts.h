// apps/sgs_qt/fonts/SgsFonts.h —— 中文字体装载与回落（UI 方案书 11.4）
//
// ★11.4：中文优先内嵌字体（resources/fonts/），缺失回落系统字体。
//   查找顺序与主题 / 音频一致（3.9.2 同一条约定）：
//     ① SGS_ART_DIR/fonts（用户外部资源，最高优先级）
//     ② 安装目录 share/sanguosha/fonts（随安装落盘）
//     ③ :/fonts（编译进 qrc 的内嵌字体）
//   ★任何一层缺失都不得报错 / 崩溃：最终总有一组候选系统字体兜底（Windows 自带
//     Microsoft YaHei 等），保证「无中文字体环境也能显示可读文本」。
#pragma once

#include <QString>
#include <QStringList>

class QGuiApplication;

namespace SgsFonts {

struct Report {
    QStringList dirs;            // 实际查找过的目录（①→③）
    QStringList loadedFamilies;  // 成功注册的字体家族（按加载顺序）
    QString chosenFamily;        // 首选家族（含中文字形者优先）
    bool cjk = false;            // chosenFamily 是否支持简体中文
    int files = 0;               // 成功注册的字体文件数
};

// 装载字体并设置 QGuiApplication 的默认字体族列表（首选 + 系统回落链）。
Report install(QGuiApplication* app);

}  // namespace SgsFonts
