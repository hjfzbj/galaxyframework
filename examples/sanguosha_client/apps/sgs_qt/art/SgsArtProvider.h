// apps/sgs_qt/art/SgsArtProvider.h —— 图片归一化唯一入口（UI 方案书 3.4）
//
// ★QML 侧统一 `source: "image://sgs/hero/guanyu@standard"` / `"image://sgs/card/sha"`，
//   禁止拼 qrc:/art / file:// 路径（V3-4 红线）。
//
// ★查找优先级（3.4）：
//   ① `SGS_ART_DIR/images/...`     —— 运行期覆盖（调试 / 便携资源包）
//   ② `<exe>/../share/sanguosha/images/...` —— 随安装分发的正式资源
//      （CMakeLists.txt 的 install 规则与总体方案书 2.6.5 的安装布局；
//        不读这一层，用户把图放进安装目录就永远不生效）
//   ③ 内嵌 `:/art/images/...`      —— 随程序编译进 qrc 的兜底资源
//   ④ 程序自绘占位 —— 由 QML 的 HeroSilhouette / CardFrame **常驻底层**承担，
//      provider 缺图时返回全透明图即可，QML 不需要写任何"资源是否存在"的分支
//      （3.5 兜底纪律 ②）。
//
// ★裁剪归一化（3.4 ★算法）：先按目标比例居中裁剪、再等比缩放；输出比例恒等于
//   ratio.hero(3:4) / ratio.card(62:87)，不拉伸、不留边、不裁掉武将头部。
//
// ★比例与焦点**不得在本类里写死**（3.1「比例常量唯一来源」/ 3.4「focusY 是唯一可调
//   参数，落在 SgsTheme.ratio.focusHero / focusCard」）：四个值全部通过构造注入的
//   SgsThemeStore 从主题包 `ratio.*` 读取，因此「后期改比例只动主题包」对 provider 同样成立。
//   未注入 store（或令牌缺失）时才退回内置默认值——那是主题包彻底损坏时的最后兜底。
#pragma once

#include <QImage>
#include <QQuickImageProvider>
#include <QSize>
#include <QString>

class SgsThemeStore;

class SgsArtProvider : public QQuickImageProvider {
public:
    // store 的生命周期必须长于本对象（main.cpp 里两者同处 main 栈帧）
    explicit SgsArtProvider(const SgsThemeStore* store = nullptr);

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;

    // 纯函数，便于静态/单元级核对；targetRatio = w/h
    static QImage normalise(const QImage& src, qreal targetRatio, qreal focusY,
                            const QSize& requestedSize);

    // 缺图占位：全透明。QML 底层自绘占位因此自然透出，布局几何零跳动。
    static QImage placeholder();

private:
    // 从主题包取数值令牌；store 为空或键缺失时返回 fallback
    qreal tokenNum(const char* key, qreal fallback) const;

    static QString externalImagesRoot();
    static QString installedImagesRoot();
    // 按相对路径（如 heroes/standard/guanyu__standard.png）依次查三层来源，返回首个命中或空
    static QString locate(const QString& rel);
    static QString findHeroFile(const QString& heroId);
    static QString findCardFile(const QString& code);

    const SgsThemeStore* store_ = nullptr;
};
