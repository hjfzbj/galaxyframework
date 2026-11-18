// apps/sgs_qt/config/SgsServerConfig.cpp —— 服务器列表读写（1.4 / 4.5.1 / 5.1）
#include "SgsServerConfig.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringList>
#include <QtDebug>

#include <algorithm>

#include "variant_list_model.h"

namespace {
constexpr const char* kBuiltinName = "本地服务器";
constexpr int kDefaultPort       = 7777;
constexpr int kDefaultWsPort     = 7778;

// 4.5.1「id 由程序生成且唯一」
QString genId(const QList<QVariantMap>& rows) {
    int n = 1;
    forever {
        const QString id = QStringLiteral("srv_%1").arg(n, 2, 10, QLatin1Char('0'));
        bool used = false;
        for (const QVariantMap& r : rows) {
            if (r.value(QStringLiteral("id")).toString() == id) { used = true; break; }
        }
        if (!used) return id;
        ++n;
    }
}

// QJsonDocument::Indented 是 4 空格；5.1 规定 2 空格缩进，这里做一次等价转换。
QByteArray toTwoSpaceJson(const QJsonObject& obj) {
    const QByteArray raw = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    QByteArray out;
    out.reserve(raw.size());
    for (const QByteArray& line : raw.split('\n')) {
        int spaces = 0;
        while (spaces < line.size() && line.at(spaces) == ' ') ++spaces;
        out.append(QByteArray(spaces / 2, ' '));
        out.append(line.mid(spaces));
        out.append('\n');
    }
    return out;
}

QVariantMap builtinEntry() {
    QVariantMap m;
    m[QStringLiteral("id")]        = QStringLiteral("srv_01");
    m[QStringLiteral("name")]      = QString::fromUtf8(kBuiltinName);
    m[QStringLiteral("alias")]     = QString();
    m[QStringLiteral("host")]      = QStringLiteral("127.0.0.1");
    m[QStringLiteral("port")]      = kDefaultPort;
    m[QStringLiteral("wsHost")]    = QString();
    m[QStringLiteral("wsPort")]    = kDefaultWsPort;
    m[QStringLiteral("transport")] = QStringLiteral("tcp");
    m[QStringLiteral("builtin")]   = true;
    m[QStringLiteral("lastUsed")]  = QString();
    m[QStringLiteral("reachable")] = false;
    return m;
}
}  // namespace

SgsServerConfig::SgsServerConfig(QObject* parent) : QObject(parent) {
    model_ = new VariantListModel(this);

    // 出厂基线：安装根 config/servers.json（只读部署副本）
    const QDir exeDir(QCoreApplication::applicationDirPath());
    factoryPath_ = QDir::cleanPath(exeDir.absoluteFilePath(QStringLiteral("../config/servers.json")));

    // ★1.4「启动读取顺序」四级：SGS_CONFIG_DIR 用户态 → AppConfigLocation 用户态
    //   → 安装根出厂基线 → 内嵌默认。前两级是**依次独立的只读候选**，不是二选一：
    //   设了 SGS_CONFIG_DIR 但文件缺失 / JSON 解析失败时，仍须回落 AppConfigLocation
    //   的用户态文件（V5-14）。写回永远只落 userPath_ 一处，绝不写安装根。
    const QString envDir = qEnvironmentVariable("SGS_CONFIG_DIR");
    const QString appCfg = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    userPath_ = QDir(envDir.isEmpty() ? appCfg : envDir)
                    .absoluteFilePath(QStringLiteral("servers.json"));
    readFallbackPath_ = QDir(appCfg).absoluteFilePath(QStringLiteral("servers.json"));
    if (readFallbackPath_ == userPath_) readFallbackPath_.clear();   // 同一路径不重复读

    load();
}

QAbstractListModel* SgsServerConfig::servers() const { return model_; }

QVariantList SgsServerConfig::toVariantList() const {
    // ★4.5.1：列表按 lastUsed 倒序（最近用过在前；从未用过的空串排最后）。
    //   稳定排序保证同 lastUsed（含全空）时保持原 JSON 顺序。
    QList<QVariantMap> sorted = rows_;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const QVariantMap& a, const QVariantMap& b) {
        const QString ta = a.value(QStringLiteral("lastUsed")).toString();
        const QString tb = b.value(QStringLiteral("lastUsed")).toString();
        return ta > tb;   // ISO 串可直接比较；空串最小 → 排最后
    });
    QVariantList out;
    out.reserve(sorted.size());
    for (const QVariantMap& r : sorted) out.push_back(QVariant(r));
    return out;
}

int SgsServerConfig::indexOf(const QString& id) const {
    for (int i = 0; i < rows_.size(); ++i) {
        if (rows_.at(i).value(QStringLiteral("id")).toString() == id) return i;
    }
    return -1;
}

QString SgsServerConfig::reload() {
    load();
    // ★1.4：解析失败 / 非法条目必须给**用户可见**提示，只写 qWarning 等于无人知晓。
    //   QML 侧「重新读取配置」与 ServerSelectPage 启动各调一次，非空即 Toast。
    return lastLoadIssue_;
}

void SgsServerConfig::load() {
    rows_.clear();
    version_ = 1;
    QString usedPath;
    // ★区分「没有任何配置文件」与「配置文件存在但用户把条目删空了」：
    //   前者才回落内置条目并告警；后者是合法状态（4.5.1 空列表引导），
    //   否则用户删光后每次启动都被塞回一条内置服务器、且每次都刷告警。
    bool anyFileLoaded = false;
    int parseFailures = 0;
    int invalidRows = 0;
    lastLoadIssue_.clear();
    activePath_.clear();

    // ★1.4「启动读取顺序」四级的前三级：SGS_CONFIG_DIR 用户态 → AppConfigLocation
    //   用户态 → 安装根出厂基线；第 4 级（内嵌默认）在循环之后按 anyFileLoaded 兜底。
    //   两个用户态路径是依次独立候选：前一路径缺文件 / 解析失败都会继续回落，
    //   而不再像旧实现那样把 userPath_ 当成唯一用户态路径（V5-14）。
    const QStringList candidates = {userPath_, readFallbackPath_, factoryPath_};
    for (const QString& path : candidates) {
        if (path.isEmpty()) continue;
        QFile f(path);
        if (!f.exists() || !f.open(QIODevice::ReadOnly)) continue;
        QJsonParseError perr{};
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &perr);
        f.close();
        if (perr.error != QJsonParseError::NoError || !doc.isObject()) {
            ++parseFailures;
            qWarning().noquote() << QStringLiteral("[sgs_qt] servers.json 解析失败，已跳过：") << path;
            continue;
        }
        anyFileLoaded = true;
        const QJsonObject root = doc.object();
        version_ = root.value(QStringLiteral("version")).toInt(1);
        const QJsonArray arr = root.value(QStringLiteral("servers")).toArray();
        for (const QJsonValue& v : arr) {
            const QVariantMap m = v.toObject().toVariantMap();
            // 逐条校验：非法条目跳过并告警，不让一条坏数据毁掉整个列表（1.4 缺失兜底）
            // ★1.4「单条字段非法逐条跳过」：校验覆盖 schema 全字段（旧实现只查
            //   name/host/port，transport 写错或 wsPort 越界会一路带到 connectToServer）。
            //   transport 缺省按 tcp 兼容旧用户态文件；wsHost 可空，非空必须是合法 host。
            const QString host = m.value(QStringLiteral("host")).toString();
            const int port = m.value(QStringLiteral("port")).toInt();
            const QString wsHost = m.value(QStringLiteral("wsHost")).toString();
            const int wsPort = m.value(QStringLiteral("wsPort")).toInt(0);
            const QString transport = m.value(QStringLiteral("transport")).toString();
            if (m.value(QStringLiteral("name")).toString().trimmed().isEmpty()
                || !validHost(host) || !validPort(port, false)
                || !validPort(wsPort, true)
                || (!wsHost.isEmpty() && !validHost(wsHost))
                || (!transport.isEmpty() && !validTransport(transport))) {
                ++invalidRows;
                qWarning().noquote() << QStringLiteral("[sgs_qt] 跳过非法服务器条目：")
                                     << m.value(QStringLiteral("name")).toString();
                continue;
            }
            QString id = m.value(QStringLiteral("id")).toString();
            if (id.isEmpty() || indexOf(id) >= 0) id = genId(rows_);
            QVariantMap row = m;
            row[QStringLiteral("id")] = id;
            rows_.append(row);
        }
        usedPath = path;
        break;
    }

    if (rows_.isEmpty() && !anyFileLoaded) {
        rows_.append(builtinEntry());
        qWarning().noquote()
            << QStringLiteral("[sgs_qt] 没有可用的 servers.json，已启用内置默认条目（127.0.0.1:7777）");
    }

    // ★1.4：把「解析失败 / 非法条目」汇总成用户可读中文提示，由 reload() 交给 QML Toast。
    if (invalidRows > 0 || parseFailures > 0) {
        lastLoadIssue_ = QStringLiteral("服务器列表有 %1 条配置无效，已忽略").arg(invalidRows);
        if (parseFailures > 0)
            lastLoadIssue_ += QStringLiteral("（%1 个配置文件解析失败，已跳过）").arg(parseFailures);
    }

    // currentId：defaultId → lastUsed 最新 → 第一条
    currentId_.clear();
    QVariantMap def;
    if (!usedPath.isEmpty()) {
        QFile f(usedPath);
        if (f.open(QIODevice::ReadOnly)) {
            def = QJsonDocument::fromJson(f.readAll()).object().toVariantMap();
            f.close();
        }
    }
    const QString defId = def.value(QStringLiteral("defaultId")).toString();
    if (!defId.isEmpty() && indexOf(defId) >= 0) currentId_ = defId;
    if (currentId_.isEmpty() && lastUsedId().length() > 0) currentId_ = lastUsedId();
    // ★空列表是合法状态（用户删空）：rows_.first() 会越界崩溃，必须判空
    if (currentId_.isEmpty() && !rows_.isEmpty())
        currentId_ = rows_.first().value(QStringLiteral("id")).toString();
    const int ci = indexOf(currentId_);
    currentName_ = ci >= 0 ? rows_.at(ci).value(QStringLiteral("name")).toString() : QString();
    // 四级全未命中（内嵌默认）时留空，QML 回落显示 userPath_ 作为写回目标。
    activePath_ = usedPath;

    model_->setItems(toVariantList());
    emit serversChanged();
    emit currentChanged();
}

QString SgsServerConfig::lastUsedId() const {
    QString bestId;
    QString bestAt;
    for (const QVariantMap& r : rows_) {
        const QString at = r.value(QStringLiteral("lastUsed")).toString();
        if (at.isEmpty()) continue;
        if (bestAt.isEmpty() || at > bestAt) { bestAt = at; bestId = r.value(QStringLiteral("id")).toString(); }
    }
    return bestId;
}

QVariantMap SgsServerConfig::entry(const QString& id) const {
    const int i = indexOf(id);
    return i >= 0 ? rows_.at(i) : QVariantMap();
}

bool SgsServerConfig::validPort(int port, bool allowZero) {
    if (allowZero && port == 0) return true;
    return port >= 1 && port <= 65535;
}

bool SgsServerConfig::validTransport(const QString& t) {
    return t == QLatin1String("tcp") || t == QLatin1String("ws");
}

bool SgsServerConfig::validHost(const QString& host) {
    const QString h = host.trimmed();
    if (h.isEmpty() || h.size() > 253) return false;
    // 禁协议前缀 / 路径 / 空格
    if (h.contains(QLatin1String("://")) || h.contains(QLatin1Char('/'))
        || h.contains(QLatin1Char(' ')) || h.contains(QLatin1Char(':'))) {
        return false;
    }
    // IPv4：四段十进制，逐段 0..255
    static const QRegularExpression ipv4(QStringLiteral("^(\\d{1,3})\\.(\\d{1,3})\\.(\\d{1,3})\\.(\\d{1,3})$"));
    const auto m = ipv4.match(h);
    if (m.hasMatch()) {
        for (int i = 1; i <= 4; ++i) {
            const int v = m.captured(i).toInt();
            if (v < 0 || v > 255) return false;
        }
        return true;
    }
    // 域名：至少两级、字母数字连字符，不允许首尾连字符 / 空标签
    static const QRegularExpression domain(
        QStringLiteral("^[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?"
                       "(\\.[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?)+$"));
    return domain.match(h).hasMatch();
}

QString SgsServerConfig::upsertServer(const QVariantMap& entryIn) {
    const QString id = entryIn.value(QStringLiteral("id")).toString();
    const QString name = entryIn.value(QStringLiteral("name")).toString().trimmed();
    const QString host = entryIn.value(QStringLiteral("host")).toString().trimmed();
    const int port = entryIn.value(QStringLiteral("port")).toInt();
    const int wsPort = entryIn.value(QStringLiteral("wsPort")).toInt();
    QString transport = entryIn.value(QStringLiteral("transport")).toString();
    if (transport.isEmpty()) transport = QStringLiteral("tcp");

    if (name.isEmpty()) return QStringLiteral("服务器显示名不能为空");
    for (const QVariantMap& r : rows_) {
        if (r.value(QStringLiteral("id")).toString() == id) continue;
        if (r.value(QStringLiteral("name")).toString() == name) {
            return QStringLiteral("服务器显示名已存在：%1").arg(name);
        }
    }
    if (!validHost(host)) return QStringLiteral("host 必须是合法 IPv4 或域名（禁 http://、禁路径、禁空格）");
    if (!validPort(port, false)) return QStringLiteral("port 必须在 1–65535");
    if (!validPort(wsPort, true)) return QStringLiteral("wsPort 必须在 0–65535（0 表示回落 port）");
    if (!validTransport(transport)) return QStringLiteral("transport 只能是 tcp 或 ws");

    QVariantMap row;
    const int existing = indexOf(id);
    if (existing >= 0) {
        row = rows_.at(existing);          // ★保留未知字段与 lastUsed/reachable/buildin
    } else {
        row[QStringLiteral("builtin")]   = false;
        row[QStringLiteral("lastUsed")]  = QString();
        row[QStringLiteral("reachable")] = false;
    }
    row[QStringLiteral("id")]        = existing >= 0 ? id : genId(rows_);
    row[QStringLiteral("name")]      = name;
    row[QStringLiteral("alias")]     = entryIn.value(QStringLiteral("alias")).toString();
    row[QStringLiteral("host")]      = host;
    row[QStringLiteral("port")]      = port;
    row[QStringLiteral("wsHost")]    = entryIn.value(QStringLiteral("wsHost")).toString();
    row[QStringLiteral("wsPort")]    = wsPort;
    row[QStringLiteral("transport")] = transport;

    const QList<QVariantMap> backup = rows_;
    if (existing >= 0) rows_[existing] = row; else rows_.append(row);

    QString err;
    if (!writeUserFile(&err)) {
        rows_ = backup;
        return err;
    }
    model_->setItems(toVariantList());
    emit serversChanged();
    if (currentId_ == row.value(QStringLiteral("id")).toString()) {
        currentName_ = name;
        emit currentChanged();
    }
    return QString();
}

QString SgsServerConfig::removeServer(const QString& id) {
    const int i = indexOf(id);
    if (i < 0) return QStringLiteral("服务器条目不存在");
    if (rows_.at(i).value(QStringLiteral("builtin")).toBool()) {
        return QStringLiteral("内置服务器不可删除（可编辑）");
    }
    const QList<QVariantMap> backup = rows_;
    rows_.removeAt(i);
    QString err;
    if (!writeUserFile(&err)) {
        rows_ = backup;
        return err;
    }
    if (currentId_ == id) {
        currentId_ = rows_.isEmpty() ? QString() : rows_.first().value(QStringLiteral("id")).toString();
        const int ci = indexOf(currentId_);
        currentName_ = ci >= 0 ? rows_.at(ci).value(QStringLiteral("name")).toString() : QString();
        emit currentChanged();
    }
    model_->setItems(toVariantList());
    emit serversChanged();
    return QString();
}

void SgsServerConfig::markUsed(const QString& id) {
    const int i = indexOf(id);
    if (i < 0) return;
    rows_[i][QStringLiteral("lastUsed")] =
        QDateTime::currentDateTime().toString(Qt::ISODate);
    currentId_ = id;
    currentName_ = rows_.at(i).value(QStringLiteral("name")).toString();
    QString err;
    if (!writeUserFile(&err)) qWarning().noquote() << QStringLiteral("[sgs_qt] 写用户态 servers.json 失败：") << err;
    model_->setItems(toVariantList());
    emit serversChanged();
    emit currentChanged();
}

void SgsServerConfig::markReachable(const QString& id, bool ok) {
    const int i = indexOf(id);
    if (i < 0) return;
    rows_[i][QStringLiteral("reachable")] = ok;
    QString err;
    if (!writeUserFile(&err)) qWarning().noquote() << QStringLiteral("[sgs_qt] 写用户态 servers.json 失败：") << err;
    model_->setItems(toVariantList());
    emit serversChanged();
}

QVariantMap SgsServerConfig::toJsonEntry(const QVariantMap& e) const {
    QVariantMap m = e;
    // reachable 属运行期结果，写盘保留（4.5.1「失败 Toast 并把 reachable=false 写回 JSON」）
    return m;
}

bool SgsServerConfig::writeUserFile(QString* err) {
    // ★绝不写源码目录、绝不写安装根 config/（1.4 唯一例外；总体方案书 2.6.5）
    const QFileInfo fi(userPath_);
    if (!QDir().mkpath(fi.absolutePath())) {
        if (err) *err = QStringLiteral("无法创建配置目录：%1").arg(fi.absolutePath());
        return false;
    }
    QJsonObject root;
    root[QStringLiteral("version")]   = version_ > 0 ? version_ : 1;
    root[QStringLiteral("defaultId")] = currentId_;
    QJsonArray arr;
    for (const QVariantMap& r : rows_) arr.append(QJsonObject::fromVariantMap(toJsonEntry(r)));
    root[QStringLiteral("servers")] = arr;

    QSaveFile f(userPath_);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (err) *err = QStringLiteral("无法写入：%1").arg(userPath_);
        return false;
    }
    f.write(toTwoSpaceJson(root));
    if (!f.commit()) {
        if (err) *err = QStringLiteral("提交失败：%1").arg(userPath_);
        return false;
    }
    return true;
}
