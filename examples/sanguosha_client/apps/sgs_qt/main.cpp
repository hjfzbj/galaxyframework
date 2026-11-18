// apps/sgs_qt/main.cpp —— Qt Quick GUI 客户端（S10 第 3 章：设计系统与自绘资源体系）
//
// ★红线 5：QML 内不写任何游戏规则。
// ★本文件只做四件事：
//   ① 起 QGuiApplication（含 3.1 强制的高 DPI 属性）
//   ② 把 GameClient / SgsThemeStore / SgsAudioProvider 暴露给 QML
//   ③ 注册 image://sgs 图片提供者（3.4 唯一入口）与 QML 单例模块
//   ④ 加载 main.qml
#include <QGuiApplication>
#include <QIcon>
#include <QImage>
#include <QList>
#include <QObject>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSize>
#include <QStringList>
#include <QTextStream>
#include <QTimer>
#include <QVariant>
#include <QtQml>

#include <cstdio>

#include "art/SgsArtProvider.h"
#include "audio/SgsAudioProvider.h"
#include "config/SgsLoginPrefs.h"
#include "config/SgsModeUiPolicy.h"
#include "config/SgsPvePrefs.h"
#include "config/SgsReplayCatalog.h"
#include "config/SgsServerConfig.h"
#include "game_client.h"
#include "theme/SgsThemeStore.h"
#include "clock/SgsMonotonicClock.h"

// ★4.2：编译期换桩。QML 侧零感知（属性 / 信号 / Q_INVOKABLE 完全同名，上下文属性名恒为 gameClient）。
#ifdef SGS_QT_USE_MOCK
#include "mock_game_client.h"
#endif

namespace {
// ★为什么要把 Qt 日志改道到 stdout：验收脚本（第 14 章 / V4-1 / V4-3）必须能
//   **机器判定"零 QML 报错"**。Windows 下 GUI 进程的 stderr 常因无控制台而被吞掉，
//   脚本只能看到空文件 → "没报错"与"没看到"无法区分。这里统一打上 `qtlog.<级别>=` 前缀，
//   既保留原文，又让脚本可以按前缀计数（warning / critical 必须为 0）。
void sgsMessageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    const char* tag = "info";
    switch (type) {
    case QtDebugMsg:    tag = "debug";    break;
    case QtInfoMsg:     tag = "info";     break;
    case QtWarningMsg:  tag = "warning";  break;
    case QtCriticalMsg: tag = "critical"; break;
    case QtFatalMsg:    tag = "fatal";    break;
    }
    QByteArray line = msg.toUtf8();
    if (ctx.file != nullptr && type >= QtWarningMsg) {
        line += "  [";
        line += ctx.file;
        line += ':';
        line += QByteArray::number(ctx.line);
        line += ']';
    }
    std::printf("qtlog.%s=%s\n", tag, line.constData());
    std::fflush(stdout);
    if (type == QtFatalMsg) std::abort();
}

// ★G-07：GUI 进程必须自行加载规则数据。
//   原状：load_hero_db/load_card_db 只在 sgs_headless/main.cpp 调用，
//   GUI 进程从不加载 → 牌名/花色/武将中文名全为空（模型 normalize 取不到 spec）。
//   与无头端共用 GameClient::loadGameData()，搜索顺序一致。
//   ★写成模板：4.2 的 Mock 变体里对象类型是 MockGameClient，但 loadGameData 同名同签名。
template <typename ClientT>
bool loadGameDataOrWarn(ClientT* client) {
    QString err;
    if (client->loadGameData(QString(), &err)) return true;
    // 卡牌库是硬依赖：缺失时界面会满屏空白，必须明确报错而不是静默继续。
    // 采用标准错误输出 + 非阻塞提示，避免引入 QtWidgets 依赖（红线：仅 QtCore/Gui/Qml/Quick）。
    qCritical().noquote() << QStringLiteral("[sgs_qt] 规则数据加载失败：") << err;
    qCritical().noquote() << QStringLiteral("[sgs_qt] 请设置 SGS_DATA_DIR，或把 data/ 放在可执行文件旁。");
    return false;
}
}  // namespace

int main(int argc, char* argv[]) {
    // ★3.1 逻辑像素与设备像素：必须在构造 QGuiApplication **之前**设置。
    //   否则 Windows 125%/150% / 2K·4K 下界面物理尺寸偏小、文字发虚，
    //   四区公式按物理像素算导致比例失真（V3-22）。
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);

    // ★验收通道：所有 QML / Qt 日志改道 stdout（见 sgsMessageHandler 注释）
    qInstallMessageHandler(&sgsMessageHandler);

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("三国杀"));
    app.setOrganizationName(QStringLiteral("sanguosha"));

    // ★业务层与 QML 的唯一接触面：只暴露属性/信号/Q_INVOKABLE，不暴露 sgs_core
    //   ★4.2 编译期换桩：**变量名与上下文属性名保持不变**（都是 gameClient），
    //     因此下面的 client.xxx 与 QML 侧 gameClient.xxx 在两种构建下逐字一致。
#ifdef SGS_QT_USE_MOCK
    MockGameClient client;
#else
    GameClient client;
#endif
    // ★栈上对象归 C++ 所有，禁止 QML 引擎二次释放（方案书 12.4.1）
    QQmlEngine::setObjectOwnership(&client, QQmlEngine::CppOwnership);

#ifdef SGS_QT_USE_MOCK
    // ★第 8 章人工取证开关（**仅 Mock 构建**，正式 Release 不存在这些分支）：
    //   --mock-pve N   起一局 N 人本地假对局（不发协议、不连服务端）
    //   演示场景另由环境变量驱动（不新增任何公共 API，保 Mock 契约与真客户端对等）：
    //     SGS_MOCK_DEMO=full  满装备 + 判定区 + 五种状态标记 + 弃牌阶段 Ask
    //     SGS_MOCK_HAND=N     本人手牌张数 0…20
    //   用途：M8-2 / M8-4 / M8-5 / M8-9 / M8-12 要求的状态真实对局几乎凑不齐，
    //   用本地假态把画面钉住才能逐像素核对叠层归位。只读检查，不改业务。
    {
        const QStringList margs = QCoreApplication::arguments();
        const int pvi = margs.indexOf(QStringLiteral("--mock-pve"));
        if (pvi >= 0 && pvi + 1 < margs.size())
            client.createPveSession(margs.at(pvi + 1).toInt(), 0);
    }
#endif

    // ★G-07：加载规则数据必须在 QML 建树之前完成，否则首批绑定的牌名/武将名为空。
    const bool dataOk = loadGameDataOrWarn(&client);
    // 数据缺失不阻断启动：界面以占位显示（V2-7 要求"明确错误提示 + 占位显示，不崩溃"）。

    // ★3.1 / 3.8.7：主题包加载器。读 qrc 基线 + SGS_ART_DIR 覆盖，逐令牌回落。
    SgsThemeStore themeStore;
    QQmlEngine::setObjectOwnership(&themeStore, QQmlEngine::CppOwnership);

    // ★8.7：全页唯一单调时钟（QElapsedTimer）。QML 只有 Date.now() 墙钟，
    //   校时/改系统时间会让倒计时跳变，故读数由 C++ 提供，QML 只读它。
    SgsMonotonicClock monotonicClock;
    QQmlEngine::setObjectOwnership(&monotonicClock, QQmlEngine::CppOwnership);

    // ★3.9：唯一播放入口。三层兜底，零音频文件也能跑完整一局。
    SgsAudioProvider audio;
    QQmlEngine::setObjectOwnership(&audio, QQmlEngine::CppOwnership);

    // ★1.4 / 4.5.1 / 5.1：服务器列表。
    //   出厂基线 = 安装根 config/servers.json（只读副本，随安装更新，程序**不写**）；
    //   用户增改删只写用户态 AppConfigLocation/servers.json 或 SGS_CONFIG_DIR
    //   （V4-25：源码树与安装根的两个 servers.json 逐字节不变）。
    SgsServerConfig serverConfig;
    QQmlEngine::setObjectOwnership(&serverConfig, QQmlEngine::CppOwnership);

    // ★6.1.0：场次级「用户可设参数白名单」策略（QML 单例）。
    //   唯一数据源是安装根 config/mode_ui.json（源码树 resources/config/ 为唯一核心源，
    //   随安装只读落盘，程序绝不写安装目录）。文件缺失/非法回落代码内默认白名单。
    SgsModeUiPolicy modeUiPolicy;
    QQmlEngine::setObjectOwnership(&modeUiPolicy, QQmlEngine::CppOwnership);

    // ★7.1.2：人机对战用户设置的用户态持久化（AppConfigLocation/pve.json，
    //   SGS_CONFIG_DIR 可覆盖）。只读写用户态，绝不碰源码树与安装根（总体方案书 2.6.5）。
    SgsPvePrefs pvePrefs;
    QQmlEngine::setObjectOwnership(&pvePrefs, QQmlEngine::CppOwnership);

    // ★4.5.2 A / 5.1：登录页「记住密码」的用户态持久化（只回填表单，不做自动登录）。
    SgsLoginPrefs loginPrefs;
    QQmlEngine::setObjectOwnership(&loginPrefs, QQmlEngine::CppOwnership);

    // ★4.5.7：录像列表只读扫描（先选录像再进回放），不解码帧、不写文件。
    SgsReplayCatalog replayCatalog;
    QQmlEngine::setObjectOwnership(&replayCatalog, QQmlEngine::CppOwnership);

    // ★诊断开关 --dump-login-prefs：离线验证「记住密码」往返，且断言用户态路径
    //   不在安装根 / 源码树内。★不输出密码明文。
    if (QCoreApplication::arguments().contains(QStringLiteral("--dump-login-prefs"))) {
        const bool ok = loginPrefs.roundtripSelfTest();
        std::printf("login_prefs.path=%s\n", qPrintable(loginPrefs.configPath()));
        std::printf("login_prefs.roundtrip=%d\n", ok ? 1 : 0);
        std::printf("login_prefs.ok=%d\n", ok ? 1 : 0);
        std::fflush(stdout);
        return ok ? 0 : 1;
    }

    // ★诊断开关 --dump-replays：离线打印录像目录与条目数（不做帧解码）。
    if (QCoreApplication::arguments().contains(QStringLiteral("--dump-replays"))) {
        const QVariantList rows = replayCatalog.entries();
        std::printf("replays.dir=%s\n", qPrintable(replayCatalog.replayDir()));
        std::printf("replays.count=%d\n", static_cast<int>(rows.size()));
        std::printf("replays.ok=%d\n", replayCatalog.replayDir().isEmpty() ? 0 : 1);
        std::fflush(stdout);
        return 0;
    }

    // ★7.1.2 诊断开关：--dump-pve-prefs 打印用户态配置的解析结果后退出（L2 门禁读它，
    //   用来验证"越界值被钳制、字段缺失逐项回落"，不需要任何 GUI 交互）。
    if (QCoreApplication::arguments().contains(QStringLiteral("--dump-pve-prefs"))) {
        const QVariantMap p = pvePrefs.load();
        QTextStream ts(stdout);
        ts << "pve_prefs path=" << pvePrefs.configPath()
           << " seat=" << p.value(QStringLiteral("seatCount")).toInt()
           << " time=" << p.value(QStringLiteral("playTimeSec")).toInt()
           << " heroPacks=" << p.value(QStringLiteral("heroPacks")).toStringList().join(QLatin1Char(','))
           << " cardPacks=" << p.value(QStringLiteral("cardPacks")).toStringList().join(QLatin1Char(','))
           << " banned=" << p.value(QStringLiteral("bannedHeroes")).toStringList().join(QLatin1Char(','))
           << " preferred=" << p.value(QStringLiteral("preferredHero")).toString()
           << Qt::endl;
        return 0;
    }

    // ★诊断开关 `--dump-logout`（离线纯内存自检，不发任何协议、不建窗口）：
    //   验证「退出登录必须清掉缓存凭据」——服务端 0x0004 后会关连接，SDK 自动重连时
    //   versionChecked 若还能读到 user_/pwd_ 就会自动重登，用户就会看到
    //   「退出登录 → 服务器选择页 → 登录页 → 首页」三段跳（2026-11-12 实测缺陷）。
    //   未连接时 login()/logout() 的消息发送都被 GalaxySession 直接丢弃，故完全离线可测。
#ifndef SGS_QT_USE_MOCK
    if (QCoreApplication::arguments().contains(QStringLiteral("--dump-logout"))) {
        client.login(QStringLiteral("probe_user"), QStringLiteral("probe_pwd"));
        const bool before = client.hasCachedCredentials();
        client.logout();
        const bool after = client.hasCachedCredentials();
        std::printf("logout.cached_before=%d\n", before ? 1 : 0);
        std::printf("logout.cached_after=%d\n", after ? 1 : 0);
        std::printf("logout.logged_in=%d\n", client.loggedIn() ? 1 : 0);
        std::printf("logout.ok=%d\n", (before && !after && !client.loggedIn()) ? 1 : 0);
        std::fflush(stdout);
        return (before && !after && !client.loggedIn()) ? 0 : 1;
    }
#endif

    // ★诊断开关 `--dump-tabs`（离线，不建窗口、不发协议）：故意注入**乱序**的 0x1040
    //   modes[]，验证大厅页签顺序恒为 mode_ui.json 的 order（普通场→人机对战→竞技场）。
    //   旧实现在线分支直接返回 0x1040 首见序，服务端改下发顺序就会把页签排乱。
    {
        const QStringList args = QCoreApplication::arguments();
        if (args.contains(QStringLiteral("--dump-tabs"))) {
            QVariantList shuffled;
            const QStringList injected = QStringList()
                << QStringLiteral("identity_arena")
                << QStringLiteral("identity_normal")
                << QStringLiteral("identity_pve");
            for (const QString& id : injected) {
                QVariantMap m;
                m[QStringLiteral("mode_id")] = id;
                shuffled.push_back(m);
            }
            modeUiPolicy.setModeInfo(shuffled);
            QStringList tabs;
            const QVariantList got = modeUiPolicy.modesOfCategory(QStringLiteral("身份局"));
            for (const QVariant& v : got) tabs << v.toString();
            QStringList expected = QStringList()
                << QStringLiteral("identity_normal")
                << QStringLiteral("identity_pve")
                << QStringLiteral("identity_arena");
            std::printf("tabs.online=%s\n", tabs.join(QLatin1Char(',')).toUtf8().constData());
            std::printf("tabs.ok=%d\n", (tabs == expected) ? 1 : 0);
            std::fflush(stdout);
            return (tabs == expected) ? 0 : 1;
        }
    }

    // ★7.1.2 诊断开关：--set-pve-prefs "seat=5;time=30;hero=standard;card=standard;ban=liubei;pick=guanyu"
    //   写用户态后立即回读打印（L2 门禁用它验证「保存落用户态 + 越界被钳制 + 源码树/安装根不变」，
    //   不需要 GUI 点击；也便于人工复现 V7-6 的保存路径）。
    {
        const QStringList args = QCoreApplication::arguments();
        const int si = args.indexOf(QStringLiteral("--set-pve-prefs"));
        if (si >= 0 && si + 1 < args.size()) {
            QVariantMap cfg;
            const QStringList parts = args.at(si + 1).split(QLatin1Char(';'), Qt::SkipEmptyParts);
            for (const QString& part : parts) {
                const int eq = part.indexOf(QLatin1Char('='));
                if (eq <= 0) continue;
                const QString k = part.left(eq).trimmed();
                const QString v = part.mid(eq + 1).trimmed();
                if (k == QStringLiteral("seat")) {
                    cfg[QStringLiteral("seatCount")] = v.toInt();
                } else if (k == QStringLiteral("time")) {
                    cfg[QStringLiteral("playTimeSec")] = v.toInt();
                } else if (k == QStringLiteral("hero") || k == QStringLiteral("card")
                           || k == QStringLiteral("ban")) {
                    QVariantList l;
                    for (const QString& one : v.split(QLatin1Char(','), Qt::SkipEmptyParts))
                        l.push_back(one.trimmed());
                    cfg[k == QStringLiteral("hero") ? QStringLiteral("heroPacks")
                        : (k == QStringLiteral("card") ? QStringLiteral("cardPacks")
                                                       : QStringLiteral("bannedHeroes"))] = l;
                } else if (k == QStringLiteral("pick")) {
                    cfg[QStringLiteral("preferredHero")] = v;
                }
            }
            const bool ok = pvePrefs.save(cfg);
            const QVariantMap back = pvePrefs.load();
            QTextStream ts(stdout);
            ts << "pve_prefs_saved=" << (ok ? 1 : 0)
               << " path=" << pvePrefs.configPath()
               << " seat=" << back.value(QStringLiteral("seatCount")).toInt()
               << " time=" << back.value(QStringLiteral("playTimeSec")).toInt()
               << " heroPacks=" << back.value(QStringLiteral("heroPacks")).toStringList().join(QLatin1Char(','))
               << " cardPacks=" << back.value(QStringLiteral("cardPacks")).toStringList().join(QLatin1Char(','))
               << " banned=" << back.value(QStringLiteral("bannedHeroes")).toStringList().join(QLatin1Char(','))
               << " preferred=" << back.value(QStringLiteral("preferredHero")).toString()
               << Qt::endl;
            return ok ? 0 : 1;
        }
    }

    // ★V6-1：把 0x1040 的 min_seats/max_seats 注入策略，建房人数下拉由服务端驱动，
    //   服务端加模式/改范围时 QML 零改动。Mock 与真实端信号签名一致，分别连接。
#ifdef SGS_QT_USE_MOCK
    QObject::connect(&client, &MockGameClient::modeInfoReceived,
                     &modeUiPolicy, [&modeUiPolicy](bool ok, int, const QVariantList& modes) {
        if (ok) modeUiPolicy.setModeInfo(modes);
    });
#else
    QObject::connect(&client, &GameClient::modeInfoReceived,
                     &modeUiPolicy, [&modeUiPolicy](bool ok, int, const QVariantList& modes) {
        if (ok) modeUiPolicy.setModeInfo(modes);
    });
#endif

    // ★`--theme <name>` 对**所有**诊断开关生效（--dump-theme / --dump-art / --dump-shot）：
    //   主题包是比例与裁剪焦点的唯一来源，验证 provider 归一化时必须能指定包。
    {
        const QStringList a = QCoreApplication::arguments();
        const int ti = a.indexOf(QStringLiteral("--theme"));
        if (ti >= 0 && ti + 1 < a.size()) themeStore.loadTheme(a.at(ti + 1));
    }

    // ★诊断开关 `--dump-theme [--theme <name>]`：打印主题解析结果后退出，不建窗口。
    //   存在的理由：V3-7（SGS_ART_DIR 命中）、V3-9/V3-19/V3-25（换主题包 / 换安装目录
    //   default.json 后色值同步变化）都需要"程序实际读到了什么"的可脚本证据。
    //   与 `sgs_headless --dump-heroes` 同类：只读自检，不做白盒单元测试（方案书 1.5 第 5 条）。
    {
        const QStringList args = QCoreApplication::arguments();
        if (args.contains(QStringLiteral("--dump-theme"))) {
            auto line = [](const char* k, const QString& v) {
                std::printf("%s=%s\n", k, v.toUtf8().constData());
            };
            line("theme.name", themeStore.themeName());
            line("theme.revision", QString::number(themeStore.revision()));
            line("theme.installedDir", themeStore.installedDir());
            line("theme.externalDir", themeStore.externalDir());
            line("theme.available", themeStore.availableThemes().join(QLatin1Char(',')));

            // 采样令牌：覆盖 color / fx / font / radius / anim / ratio / size / ink 八段，
            // 任一段解析失败都会在这里显形。
            const char* const keys[] = {
                "color.bg.base", "color.bg.panel", "color.card.paper", "color.text.main",
                "color.gold", "color.gold.bright", "color.action.primary.from",
                "color.kingdom.shu", "color.semantic.danger", "color.phase.play",
                "fx.sha", "fx.gold", "font.body", "font.calligraphy",
                "radius.md", "anim.turn", "ratio.hero", "ratio.card",
                "size.cardW", "ink.strokeCount"};
            for (const char* k : keys) {
                const QVariant v = themeStore.token(QString::fromLatin1(k));
                const QString text = v.isValid() ? v.toString() : QStringLiteral("<missing>");
                std::printf("token.%s=%s\n", k, text.toUtf8().constData());
            }
            std::printf("theme.ok=%d\n",
                        themeStore.token(QStringLiteral("color.bg.base")).isValid() ? 1 : 0);
            std::fflush(stdout);
            return 0;
        }
    }

    // ★诊断开关 `--dump-art <id> [--w <px>]`：打印 provider 归一化后的实际尺寸/比例。
    //   存在的理由：V3-14「投入 1:1 / 16:9 / 9:16 图，输出恒为 3:4 / 62:87」必须能脚本判定，
    //   而不是靠肉眼看截图。缺图时输出 art.placeholder=1（全透明 1×1），据此判定 V3-7。
    {
        const QStringList args = QCoreApplication::arguments();
        const int ai = args.indexOf(QStringLiteral("--dump-art"));
        if (ai >= 0) {
            const QString id = (ai + 1 < args.size()) ? args.at(ai + 1) : QString();
            int wantW = 120;
            const int wi = args.indexOf(QStringLiteral("--w"));
            if (wi >= 0 && wi + 1 < args.size()) wantW = args.at(wi + 1).toInt();

            SgsArtProvider probe(&themeStore);
            QSize got;
            const QImage img = probe.requestImage(id, &got, QSize(wantW, 0));
            const double ratio = (img.height() > 0)
                                     ? static_cast<double>(img.width()) / img.height() : 0.0;
            std::printf("art.id=%s\n", id.toUtf8().constData());
            std::printf("art.size=%dx%d\n", got.width(), got.height());
            std::printf("art.ratio=%.6f\n", ratio);
            // 全透明 1×1 == 缺图占位（QML 底层 HeroSilhouette / CardFrame 会透出）
            const bool transparent = (got.width() == 1 && got.height() == 1
                                      && img.pixelColor(0, 0).alpha() == 0);
            std::printf("art.placeholder=%d\n", transparent ? 1 : 0);
            std::fflush(stdout);
            return 0;
        }
    }

    QQmlApplicationEngine engine;

    // ★3.4：图片归一化唯一入口。addImageProvider 接管所有权，必须 new。
    //   ★把 themeStore 注入 provider：比例与裁剪焦点从主题包 ratio.* 读取（3.1 唯一来源）。
    engine.addImageProvider(QStringLiteral("sgs"), new SgsArtProvider(&themeStore));

    // ★QML 单例模块
    //   Sgs.Core  —— C++ 基础设施（主题存储 / 音频）
    //   Sgs.Theme —— QML 只读单例（SgsTheme / SgsIcons）
    qmlRegisterSingletonInstance("Sgs.Core", 1, 0, "SgsThemeStore", &themeStore);
    qmlRegisterSingletonInstance("Sgs.Core", 1, 0, "SgsAudio", &audio);
    qmlRegisterSingletonInstance("Sgs.Core", 1, 0, "SgsMonotonicClock", &monotonicClock);
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/qml/theme/SgsTheme.qml")),
                             "Sgs.Theme", 1, 0, "SgsTheme");
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/qml/theme/SgsIcons.qml")),
                             "Sgs.Theme", 1, 0, "SgsIcons");

    // ★第 4 章：Sgs.Ui —— 页面层 UI 本地态（AppUi）+ 服务器列表（SgsServerConfig）
    //   AppUi 用 qmlRegisterSingletonType(QUrl) 而不是 context property：
    //   15 个页面都要读同一份，而 QML 的 id 不能跨文件引用（AppUi.qml 头注释同口径）。
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/qml/state/AppUi.qml")),
                             "Sgs.Ui", 1, 0, "AppUi");
    qmlRegisterSingletonInstance("Sgs.Ui", 1, 0, "SgsServerConfig", &serverConfig);
    // ★第 6 章：白名单策略单例（QML 用 SgsModeUiPolicy.policy/exposes/seatOptions/timeOptions）
    qmlRegisterSingletonInstance("Sgs.Ui", 1, 0, "SgsModeUiPolicy", &modeUiPolicy);
    // ★7.1.2：PVE 用户设置的读写入口（QML 只调 load/save/configPath）
    qmlRegisterSingletonInstance("Sgs.Ui", 1, 0, "SgsPvePrefs", &pvePrefs);
    // ★4.5.2 A / 5.1：登录页记住密码（只回填表单）
    qmlRegisterSingletonInstance("Sgs.Ui", 1, 0, "SgsLoginPrefs", &loginPrefs);
    // ★4.5.7：录像列表只读扫描
    qmlRegisterSingletonInstance("Sgs.Ui", 1, 0, "SgsReplayCatalog", &replayCatalog);

    engine.rootContext()->setContextProperty(QStringLiteral("gameClient"), &client);
    engine.rootContext()->setContextProperty(QStringLiteral("gameDataReady"), dataOk);

    // ★调试模式（5.2 / V5-3 / V5-15）：SGS_DEBUG=1 或 --debug 开启。
    //   作用仅限呈现层：错误 toast 附加码值、StatusBar 显示 host:port；
    //   不改业务状态、不发协议、不写任何配置（与无头端 --debug-tools 同语义）。
    {
        bool dbg = qEnvironmentVariableIntValue("SGS_DEBUG") != 0;
        if (QCoreApplication::arguments().contains(QStringLiteral("--debug"))) dbg = true;
        engine.rootContext()->setContextProperty(QStringLiteral("sgsDebug"), dbg);
    }

    // ★诊断开关 `--shot-hold-fx`：把第 10 章的**动效时长整体放大 8 倍**（慢放）。
    //   存在的理由：3.8.3 的动效全在 240–600ms，`--shot-delay` 的采样几乎不可能与
    //   某一条动画对齐 —— 不慢放，V10-8 / V10-11 这类「看得见且落在该座位上」的判据
    //   就只能靠运气截图。语义 = "让短时特效停留得够久，能截到/看清"。
    //   由 main.qml 转写进 `SgsTheme.holdScale`（`pragma Singleton` 读不到 context 属性）；
    //   与 `--dump-shot` / `--shot-delay` / `--shot-crop` 同一性质：只读自检，
    //   不改业务状态、不发协议、不影响真实对局的时长（不加该开关时行为完全不变）。
    engine.rootContext()->setContextProperty(
        QStringLiteral("sgsFxHold"),
        QCoreApplication::arguments().contains(QStringLiteral("--shot-hold-fx")));

    // ★诊断开关 `--reduce-motion`：启动即把 `SgsTheme.reduceMotion` 置 true（10.3.2 第 5 条）。
    //   为什么需要它：设置页那个开关只对**人手动点击**有效，无头截图/自动化没有入口，
    //   于是「减少动效」这条红线长期只能靠"读代码里有 reduceMotion"来自证（假绿）。
    //   与 `--shot-hold-fx` 同一性质：只读自检，不改业务状态、不发协议、不影响真实性对局。
    //   由 main.qml 转写进单例（`pragma Singleton` 读不到 context 属性，实测）。
    engine.rootContext()->setContextProperty(
        QStringLiteral("sgsReduceMotion"),
        QCoreApplication::arguments().contains(QStringLiteral("--reduce-motion")));

    // ★Qt 运行时由 apps/sgs_qt/CMakeLists.txt 末尾「按需部署」段落显式安装到
    //   <安装根>/bin/qml/（QtQuick.2、QtQuick/Window.2、QtQuick/Shapes、QtQml），
    //   不经过 windeployqt。`<appdir>/qml` 不在 QQmlEngine 的默认 import path 里，
    //   必须在这里显式追加；否则 `import QtQuick.Window` 会报 module not installed。
    engine.addImportPath(QCoreApplication::applicationDirPath() + QStringLiteral("/qml"));

    // ★诊断开关 `--page <pages/XxxPage.qml>`：强制从某个页面起步（只影响"先看哪一页"）。
    //   存在的理由：V4-8（15 页区域齐备）/ V4-10（四档分辨率）/ V4-14（四区几何）都要能在
    //   **不登录、不连服务器**的前提下逐页取证据；否则内页永远不可达，脚本无法验证。
    //   ★它不改任何业务状态、不发协议，只在路由之前把 Loader 的 source 钉成指定页。
    //   默认空串 = 完全按 4.3 状态机路由。
    {
        QString forced;
        const QStringList args = QCoreApplication::arguments();
        const int pi = args.indexOf(QStringLiteral("--page"));
        if (pi >= 0 && pi + 1 < args.size()) forced = args.at(pi + 1);
        engine.rootContext()->setContextProperty(QStringLiteral("startupPage"), forced);
    }

    // ★诊断开关 `--match-kind <pve|comingSoon>`：只用于把 MatchPage 钉到某一态取证据。
    //   存在的理由：V7-8 / V7-9 / V7-11 的判据是「竞技场占位页面长什么样、有没有发 0x1082」，
    //   而 comingSoon 态在正式构建里**没有任何入口能点进去**（7.2 明确"不做可见入口"），
    //   不钉住这一态就永远取不到画面证据。与 --page / --dialog 同一性质：只改"先看哪一态"，
    //   不改任何业务状态、不发任何协议（真正的 0x1082 发送点在 ModeSelectPage，本开关碰不到）。
    {
        QString kind;
        const QStringList args = QCoreApplication::arguments();
        const int ki = args.indexOf(QStringLiteral("--match-kind"));
        if (ki >= 0 && ki + 1 < args.size()) kind = args.at(ki + 1);
        engine.rootContext()->setContextProperty(QStringLiteral("startupMatchKind"), kind);
    }

    // ★诊断开关 `--lobby-category <name>`：把首页大按钮/大厅页签钉到指定大类取证据。
    //   与 --page / --match-kind 同一性质：只改"先看哪一态"，不发协议。
    //   用法：--lobby-category 身份局 --page pages/ModeLobbyPage.qml
    {
        QString cat;
        const QStringList args = QCoreApplication::arguments();
        const int ci = args.indexOf(QStringLiteral("--lobby-category"));
        if (ci >= 0 && ci + 1 < args.size()) cat = args.at(ci + 1);
        engine.rootContext()->setContextProperty(QStringLiteral("startupLobbyCategory"), cat);
    }

    // ★诊断开关 `--lobby-mode <modeId>`：把大厅页签钉到指定场次（如 identity_arena）。
    //   理由与 --match-kind 同源：竞技场页签的 V7-9 构图证据需要能钉到该页签；
    //   --lobby-category 只落到大类首场次（普通场），钉不到第三页签。
    //   与 --lobby-category 同一性质：只改"先看哪一页签"，不发协议、不改业务状态。
    //   用法：--lobby-category 身份局 --lobby-mode identity_arena --page pages/ModeLobbyPage.qml
    {
        QString mid;
        const QStringList args = QCoreApplication::arguments();
        const int mi = args.indexOf(QStringLiteral("--lobby-mode"));
        if (mi >= 0 && mi + 1 < args.size()) mid = args.at(mi + 1);
        engine.rootContext()->setContextProperty(QStringLiteral("startupLobbyMode"), mid);
    }

    // ★诊断开关 `--settings-tab <id>`：把设置页左栏钉到指定 tab（音频 / 画面 / 录像 /
    //   连接 / 账号安全）。理由与 --lobby-mode 同源：账号安全 tab 在正式构建里只能手点，
    //   取「改密表单是否错位 / 账号信息是否齐全」的证据必须能直接钉进去。
    //   与其它诊断开关同一性质：只改"先看哪一栏"，不发协议、不写业务状态。
    //   用法：--settings-tab account --page pages/SettingsPage.qml
    {
        QString sid;
        const QStringList args = QCoreApplication::arguments();
        const int ti = args.indexOf(QStringLiteral("--settings-tab"));
        if (ti >= 0 && ti + 1 < args.size()) sid = args.at(ti + 1);
        engine.rootContext()->setContextProperty(QStringLiteral("startupSettingsTab"), sid);
    }

    // ★诊断开关 `--picker-mode <pick|ban>`（#192）：把武将选择弹窗钉到「点将」或
    //   「禁将」形态取证据。禁将态（多选 + 包级全选/反选）在正式构建里必须先点
    //   「选择禁将」才能看到，取「多选行 / 全选反选按钮 / 上限提示是否错位」的证据
    //   必须能直接钉进去。与其它诊断开关同一性质：只改"先看哪种形态"，不发协议、
    //   不写业务状态、不改任何几何。
    //   用法：--picker-mode ban --page dialogs/HeroPicker.qml
    {
        QString pm;
        const QStringList args = QCoreApplication::arguments();
        const int pi = args.indexOf(QStringLiteral("--picker-mode"));
        if (pi >= 0 && pi + 1 < args.size()) pm = args.at(pi + 1);
        engine.rootContext()->setContextProperty(QStringLiteral("startupPickerMode"), pm);
    }

    // ★诊断开关 `--seat-count <2..8>`：把对局页座位环钉到指定人数取证据（V8-1 / V8-23
    //   / V8-24 / V8-32）。与 --page 同一性质：只改「先看几人局」的展示数据，不发协议、
    //   不写 GameClient、不改四区几何。默认 0 = 完全按 gameClient.roomInfo / playerCount。
    {
        int n = 0;
        const QStringList args = QCoreApplication::arguments();
        const int si = args.indexOf(QStringLiteral("--seat-count"));
        if (si >= 0 && si + 1 < args.size()) n = args.at(si + 1).toInt();
        engine.rootContext()->setContextProperty(QStringLiteral("startupSeatCount"), n);
    }

    // ★诊断开关 `--dialog <Name>[*]`：启动后立刻打开指定模态（用于取「对话框是否完整
    //   落在窗口内 / 文字是否可读」的画面证据）。与 --page 同一性质：只改"先看什么"，
    //   不写业务状态、不发协议。带 `*` 表示追加 ServerEdit 的 add 参数（如 ServerEdit*）。
    {
        QString dlg;
        const QStringList args = QCoreApplication::arguments();
        const int di = args.indexOf(QStringLiteral("--dialog"));
        if (di >= 0 && di + 1 < args.size()) dlg = args.at(di + 1);
        engine.rootContext()->setContextProperty(QStringLiteral("startupDialog"), dlg);
    }

    // ★诊断开关 `--info-card <Id>`：启动后立刻打开 z=25 资料浮层（PlayerInfoCard /
    //   HeroDetailCard）。理由与 --dialog 同源：资料浮层只能手点座位卡打开，取
    //   「弹窗是否居中 / 有无背景金框 / 是否被截断」的画面证据必须能直接钉进去
    //   （2026-11-16 InfoCardLayer 缺 anchors.fill 缺陷的回归取证）。与 --dialog
    //   同一性质：只改"先看哪一态"，不写业务状态；PlayerInfoCard 的资料由
    //   gameClient.queryProfile 回执填充（Mock 变体即时回包，正式版失败显"资料暂不可用"）。
    {
        QString card;
        const QStringList args = QCoreApplication::arguments();
        const int ci = args.indexOf(QStringLiteral("--info-card"));
        if (ci >= 0 && ci + 1 < args.size()) card = args.at(ci + 1);
        engine.rootContext()->setContextProperty(QStringLiteral("startupInfoCard"), card);
    }

    // ★诊断开关 `--exit-confirm`（第 4 章 M-4 / V4-15 取证）：启动后走一次
    //   GamePage.confirmExit()，把 4.5.5「返回 = 逃跑」的二次确认模态弹出来截图。
    //   配合 Mock 变体的 SGS_MOCK_DEAD=1 可分别取「存活 → 判定为逃跑」与
    //   「阵亡 → 不判逃跑」两态。只读性质：只弹确认框，onOk 不被触发，
    //   因此不发 leaveRoom / leavePveSession、不改任何业务状态。
    {
        engine.rootContext()->setContextProperty(
            QStringLiteral("startupExitConfirm"),
            QCoreApplication::arguments().contains(QStringLiteral("--exit-confirm")));
    }

    // ★诊断开关 `--dump-route`：不建窗口，逐条打印 4.3 状态表的路由结果后退出。
    //   存在的理由：V4-5「路由正确」与 V4-21「选将期路由」的判据是"某个状态组合应落到某页"，
    //   必须能脚本逐条核对，而不是只靠人肉点界面。判据本身来自 qml/js/route.js::table()，
    //   **不在 C++ 里另写一份**（否则就是第二套路由规则）。
    if (QCoreApplication::arguments().contains(QStringLiteral("--dump-route"))) {
        QQmlComponent comp(&engine);
        comp.setData(QByteArray(
            "import QtQml 2.15\n"
            "import \"qrc:/qml/js/route.js\" as Route\n"
            "QtObject {\n"
            "    function dump() {\n"
            "        var out = \"\";\n"
            "        var rows = Route.table();\n"
            "        for (var i = 0; i < rows.length; ++i) {\n"
            "            out += \"route.case=\" + rows[i].case + \"\\n\";\n"
            "            out += \"route.page=\" + Route.name(Route.resolve(rows[i].state)) + \"\\n\";\n"
            "        }\n"
            "        return out;\n"
            "    }\n"
            "}\n"), QUrl(QStringLiteral("qrc:/qml/js/_route_dump.qml")));
        if (comp.isError()) {
            for (const QQmlError& e : comp.errors())
                std::printf("route.error=%s\n", e.toString().toUtf8().constData());
            std::printf("route.ok=0\n");
            std::fflush(stdout);
            return 2;
        }
        QObject* holder = comp.create();
        QVariant text;
        if (holder != nullptr) {
            QMetaObject::invokeMethod(holder, "dump", Q_RETURN_ARG(QVariant, text));
            delete holder;
        }
        const QString s = text.toString();
        std::printf("%s", s.toUtf8().constData());
        std::printf("route.ok=%d\n", s.isEmpty() ? 0 : 1);
        std::fflush(stdout);
        return s.isEmpty() ? 2 : 0;
    }

    // ★诊断开关 `--dump-seat-layout`：不建窗口，直接调 js/layout.js::solveSeatLayout()
    //   把 2…8 人的分区形态 / seatW / 每个座位矩形逐条打印后退出。
    //   存在的理由：V8-23 判据是「与 8.1.4 基准表一致（±1dp）、无重叠、无越界、均不
    //   与 stage 相交、seatW 由运行时算法算出」，必须能脚本逐档量测而不是人肉看图。
    //   ★判据本身来自同一个 Layout 函数，C++ 里**不另写一份坐标表**（与 --dump-route 同理）。
    //   用法：--dump-seat-layout [--seat-size 1024x516] [--seat-count 8]
    //                           [--ratio-hero 0.75] [--seat-gap 12]
    if (QCoreApplication::arguments().contains(QStringLiteral("--dump-seat-layout"))) {
        const QStringList args = QCoreApplication::arguments();
        auto valAfter = [&args](const QString& key, const QString& def) -> QString {
            const int i = args.indexOf(key);
            return (i >= 0 && i + 1 < args.size()) ? args.at(i + 1) : def;
        };
        const QStringList wh = valAfter(QStringLiteral("--seat-size"),
                                        QStringLiteral("1024x516")).split(QLatin1Char('x'));
        const int cw = wh.size() == 2 ? wh.at(0).toInt() : 1024;
        const int ch = wh.size() == 2 ? wh.at(1).toInt() : 516;
        const double ratio = valAfter(QStringLiteral("--ratio-hero"),
                                      QStringLiteral("0.75")).toDouble();
        const double gap = valAfter(QStringLiteral("--seat-gap"),
                                    QStringLiteral("12")).toDouble();
        const double padX = valAfter(QStringLiteral("--pad-x"),
                                     QStringLiteral("16")).toDouble();
        const double padY = valAfter(QStringLiteral("--pad-y"),
                                     QStringLiteral("12")).toDouble();
        const int only = valAfter(QStringLiteral("--seat-count"),
                                  QStringLiteral("0")).toInt();

        const QString qml = QStringLiteral(
            "import QtQml 2.15\n"
            "import \"qrc:/qml/js/layout.js\" as Layout\n"
            "QtObject {\n"
            "  function dump() {\n"
            "    var cw = %1, ch = %2, ratio = %3, gap = %4, padX = %5, padY = %6, only = %7;\n"
            "    var out = \"seatlayout.viewport=\" + cw + \"x\" + ch + \"\\n\";\n"
            "    for (var n = 2; n <= 8; ++n) {\n"
            "      if (only > 0 && only !== n) continue;\n"
            "      var L = Layout.solveSeatLayout(cw, ch, n, ratio, padX, padY, gap);\n"
            "      out += \"seatlayout.n=\" + n + \"\\n\";\n"
            "      out += \"seatlayout.seatW=\" + L.seatW + \"\\n\";\n"
            "      out += \"seatlayout.unitH=\" + L.unitH + \"\\n\";\n"
            "      out += \"seatlayout.nTop=\" + L.nTop + \"\\n\";\n"
            "      out += \"seatlayout.nSide=\" + L.nSide + \"\\n\";\n"
            "      out += \"seatlayout.degraded=\" + (L.degraded ? 1 : 0) + \"\\n\";\n"
            "      out += \"seatlayout.forced=\" + (L.forced ? 1 : 0) + \"\\n\";\n"
            "      var st = L.stage;\n"
            "      out += \"seatlayout.stage=\" + st.x + \",\" + st.y + \",\" + st.w + \",\" + st.h + \"\\n\";\n"
            "      for (var i = 0; i < L.rects.length; ++i) {\n"
            "        var r = L.rects[i];\n"
            "        out += \"seatlayout.slot.\" + n + \".\" + i + \"=\"\n"
            "               + r.x + \",\" + r.y + \",\" + r.w + \",\" + r.h + \"\\n\";\n"
            "      }\n"
            "    }\n"
            "    return out;\n"
            "  }\n"
            "}\n")
            .arg(cw).arg(ch).arg(ratio, 0, 'f', 6).arg(gap, 0, 'f', 4)
            .arg(padX, 0, 'f', 4).arg(padY, 0, 'f', 4).arg(only);

        QQmlComponent comp(&engine);
        comp.setData(qml.toUtf8(), QUrl(QStringLiteral("qrc:/qml/js/_seat_layout_dump.qml")));
        if (comp.isError()) {
            for (const QQmlError& e : comp.errors())
                std::printf("seatlayout.error=%s\n", e.toString().toUtf8().constData());
            std::printf("seatlayout.ok=0\n");
            std::fflush(stdout);
            return 2;
        }
        QObject* holder = comp.create();
        QVariant text;
        if (holder != nullptr) {
            QMetaObject::invokeMethod(holder, "dump", Q_RETURN_ARG(QVariant, text));
            delete holder;
        }
        const QString s = text.toString();
        std::printf("%s", s.toUtf8().constData());
        std::printf("seatlayout.ok=%d\n", s.isEmpty() ? 0 : 1);
        std::fflush(stdout);
        return s.isEmpty() ? 2 : 0;
    }

    const QUrl url(QStringLiteral("qrc:/qml/main.qml"));
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreated,
                     &app, [url](QObject* obj, const QUrl& objUrl) {
        if (obj == nullptr && url == objUrl) QCoreApplication::exit(1);
    }, Qt::QueuedConnection);
    engine.load(url);
    if (engine.rootObjects().isEmpty()) return 1;

    // ★诊断开关 `--dump-geometry [--shot-size WxH]`：打印 4.5.5 四区的**实际几何**后退出。
    //   存在的理由：V4-14 的判据是"四区边界与 4.5.5 公式一致（±1dp）"，必须能脚本量测；
    //   V4-9 的"中央表演区不被遮挡"也先要量出 stage 的矩形。
    //   与 --dump-theme / --dump-art / --dump-shot 同一性质：只读自检，不改业务状态。
    {
        const QStringList args = QCoreApplication::arguments();
        if (args.contains(QStringLiteral("--dump-geometry"))) {
            QString sizeArg;
            const int zi = args.indexOf(QStringLiteral("--shot-size"));
            if (zi >= 0 && zi + 1 < args.size()) sizeArg = args.at(zi + 1);

            // 先按需改尺寸，等一帧重排后再量
            QTimer::singleShot(150, &app, [&engine, sizeArg]() {
                if (engine.rootObjects().isEmpty()) return;
                auto* win = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
                if (win == nullptr || sizeArg.isEmpty()) return;
                const QStringList wh = sizeArg.split(QLatin1Char('x'));
                if (wh.size() == 2) {
                    const QSize want(wh.at(0).toInt(), wh.at(1).toInt());
                    win->resize(want);
                    // ★某些 QPA 插件（minimal/offscreen）不会把窗口几何变更转成 resize 事件，
                    //   contentItem 就停在旧尺寸 → 量到的是上一次布局。这里显式同步一次，
                    //   保证"量到的就是这次请求的视口"（否则 V4-14 会误判为布局不随视口变化）。
                    if (QQuickItem* ci = win->contentItem()) {
                        ci->setSize(QSizeF(want.width(), want.height()));
                    }
                }
            });
            QTimer::singleShot(900, &app, [&engine]() {
                if (engine.rootObjects().isEmpty()) {
                    std::printf("geometry.ok=0\n");
                    std::fflush(stdout);
                    QCoreApplication::exit(3);
                    return;
                }
                auto* win = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
                auto* rootItem = win != nullptr ? win->contentItem() : nullptr;
                if (rootItem == nullptr) {
                    std::printf("geometry.ok=0\n");
                    std::fflush(stdout);
                    QCoreApplication::exit(3);
                    return;
                }
                std::printf("geometry.window=%dx%d\n", win->width(), win->height());
                std::printf("geometry.dpr=%.3f\n", win->devicePixelRatio());
                // ★用 childItems() 手工递归，而不是 QObject::findChildren<QQuickItem*>()：
                //   QML 里"视觉父级"与"QObject 父级"并非总是同一个对象（例如 Loader/Repeater
                //   创建后再 reparent 的情形），findChildren 会漏掉这一类子树。
                QHash<QString, QQuickItem*> byName;
                std::function<void(QQuickItem*)> walk = [&](QQuickItem* it) {
                    if (it == nullptr) return;
                    if (!it->objectName().isEmpty() && !byName.contains(it->objectName()))
                        byName.insert(it->objectName(), it);
                    for (QQuickItem* c : it->childItems()) walk(c);
                };
                walk(rootItem);
                std::printf("geometry.items=%d\n", int(byName.size()));

                // ★第 8 章 V8-23 / V8-24 / V8-43：额外输出每个座位卡与 SeatTurnStrip
                //   三段紧挨控件的**绝对几何**，供 L2 逐座位量测「文字底边 == 条顶边」。
                //   这里不去重（byName 用 objectName 做 key 会丢掉同名 Repeater 子项），
                //   改按 childItems() 递归顺序收集，编号与 slot 顺序一致。
                QList<QQuickItem*> seatCards, turnStrips, phaseLabels, timerBars, breathGaps;
                std::function<void(QQuickItem*)> walk8 = [&](QQuickItem* it) {
                    if (it == nullptr) return;
                    const QString nm = it->objectName();
                    if (nm.startsWith(QStringLiteral("sgs.seat."))) seatCards.append(it);
                    else if (nm == QStringLiteral("sgs.seatTurnStrip")) turnStrips.append(it);
                    else if (nm == QStringLiteral("sgs.phaseGlowLabel")) phaseLabels.append(it);
                    else if (nm == QStringLiteral("sgs.seatTimerBar")) timerBars.append(it);
                    else if (nm == QStringLiteral("sgs.breathGap")) breathGaps.append(it);
                    for (QQuickItem* c : it->childItems()) walk8(c);
                };
                walk8(rootItem);
                auto dump8 = [&](const char* tag, const QList<QQuickItem*>& list) {
                    std::printf("geometry.%sCount=%d\n", tag, int(list.size()));
                    for (int i = 0; i < list.size(); ++i) {
                        QQuickItem* it = list.at(i);
                        const QRectF r = it->mapRectToItem(rootItem,
                            QRectF(0, 0, it->width(), it->height()));
                        std::printf("geometry.%s.%d=%.2f,%.2f,%.2f,%.2f\n",
                                    tag, i, r.x(), r.y(), r.width(), r.height());
                    }
                };
                dump8("seat", seatCards);
                dump8("turnStrip", turnStrips);
                dump8("phaseGlow", phaseLabels);
                dump8("timerBar", timerBars);
                dump8("breathGap", breathGaps);

                const char* const names[] = {
                    "sgs.menuBar", "sgs.centerArea", "sgs.chatArea", "sgs.userArea",
                    "sgs.stage", "sgs.equipCol", "sgs.handCol", "sgs.heroCol", "sgs.actionCol",
                    // ★D8-17：顶部两条常驻条（信息条 / 出牌计时条）必须能被量测，
                    //   否则「是否压住顶排座位」只能靠人眼看截图。
                    "sgs.gameInfoBar", "sgs.playTimerBar"
                };
                int found = 0;
                for (const char* n : names) {
                    QQuickItem* target = byName.value(QString::fromLatin1(n), nullptr);
                    if (target == nullptr) {
                        std::printf("geometry.%s=<absent>\n", n);
                        continue;
                    }
                    const QRectF r = target->mapRectToItem(rootItem,
                                                           QRectF(0, 0, target->width(), target->height()));
                    std::printf("geometry.%s=%.0f,%.0f,%.0f,%.0f\n", n,
                                r.x(), r.y(), r.width(), r.height());
                    ++found;
                }
                std::printf("geometry.found=%d\n", found);
                std::printf("geometry.ok=%d\n", found >= 4 ? 1 : 0);
                std::fflush(stdout);
                QCoreApplication::exit(found >= 4 ? 0 : 4);
            });
        }
    }

    // ★诊断开关 `--dump-shot <png> [--shot-size WxH] [--shot-delay ms]`：
    //   抓取当前窗口写 PNG 后退出。存在的理由：V3-5 / V3-13 / V3-18 / V3-20 / V3-21 / V3-22
    //   的判据是"看得见"，必须能取到可逐像素核对的画面证据，而不是只写"人工看过"。
    //   与 `--dump-theme` / `--dump-art` 同一性质：只读自检，不改任何业务状态。
    {
        const QStringList args = QCoreApplication::arguments();
        const int si = args.indexOf(QStringLiteral("--dump-shot"));
        if (si >= 0 && si + 1 < args.size()) {
            const QString path = args.at(si + 1);
            int delay = 800;
            const int di = args.indexOf(QStringLiteral("--shot-delay"));
            if (di >= 0 && di + 1 < args.size()) delay = args.at(di + 1).toInt();
            QString sizeArg;
            const int zi = args.indexOf(QStringLiteral("--shot-size"));
            if (zi >= 0 && zi + 1 < args.size()) sizeArg = args.at(zi + 1);
            // ★`--shot-crop x,y,w,h`（逻辑像素）：只截取指定矩形并按原分辨率输出。
            //   存在的理由：文字对比度 / 控件是否被裁切这类判据在 1280×800 全图上
            //   肉眼不可辨，必须能取局部原尺寸证据（与 --dump-shot 同一性质，只读自检）。
            QRect cropRect;
            {
                const int ci = args.indexOf(QStringLiteral("--shot-crop"));
                if (ci >= 0 && ci + 1 < args.size()) {
                    const QStringList v = args.at(ci + 1).split(QLatin1Char(','));
                    if (v.size() == 4)
                        cropRect = QRect(v.at(0).toInt(), v.at(1).toInt(),
                                         v.at(2).toInt(), v.at(3).toInt());
                }
            }

            QTimer::singleShot(delay, &app, [&engine, path, sizeArg, cropRect]() {
                if (engine.rootObjects().isEmpty()) {
                    std::printf("shot.ok=0\n");
                    std::fflush(stdout);
                    QCoreApplication::exit(3);
                    return;
                }
                auto* win = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
                if (win == nullptr) {
                    std::printf("shot.ok=0\n");
                    std::fflush(stdout);
                    QCoreApplication::exit(3);
                    return;
                }
                auto grab = [win, path, cropRect]() {
                    QImage img = win->grabWindow();
                    if (!cropRect.isEmpty()) {
                        const qreal dpr = win->devicePixelRatio();
                        img = img.copy(QRect(qRound(cropRect.x() * dpr), qRound(cropRect.y() * dpr),
                                             qRound(cropRect.width() * dpr),
                                             qRound(cropRect.height() * dpr)));
                    }
                    const bool ok = !img.isNull() && img.save(path);
                    std::printf("shot.path=%s\n", path.toUtf8().constData());
                    std::printf("shot.size=%dx%d\n", img.width(), img.height());
                    std::printf("shot.logical=%dx%d\n", win->width(), win->height());
                    std::printf("shot.dpr=%.3f\n", win->devicePixelRatio());
                    std::printf("shot.ok=%d\n", ok ? 1 : 0);
                    std::fflush(stdout);
                    QCoreApplication::exit(ok ? 0 : 4);
                };
                QSize want;
                if (!sizeArg.isEmpty()) {
                    const QStringList wh = sizeArg.split(QLatin1Char('x'));
                    if (wh.size() == 2) want = QSize(wh.at(0).toInt(), wh.at(1).toInt());
                }
                if (want.isValid()) {
                    win->resize(want);
                    // 改尺寸后必须等一帧重排渲染，否则抓到的是旧几何
                    QTimer::singleShot(400, win, grab);
                } else {
                    grab();
                }
            });
        }
    }

    return app.exec();
}
