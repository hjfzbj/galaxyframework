// src/plugin_config.cpp
// 实现见 plugin_config.hpp 的加载规则说明。
//
// JSON 解析器：nlohmann/json v3.11.3（L1 官方发布版单头文件，MIT）。
// 按方案书 2.5 第 3 条 T4：只取官方发布版的 json.hpp 单文件（约 24.4k 行，
// 即全库），置于 sgs_core/third_party/nlohmann/json.hpp，同目录附
// LICENSE.MIT——共 2 个文件；严禁引入上游 include/nlohmann/detail/ 那 40+
// 个拆分头文件（那属于仓库源码树，不是发布版）。随 sgs_core 目录整体分发。
// 方案书 8.2：插件业务层读 config/sanguosha*.json 直接复用此解析器，
// 禁止第二份实现、禁止自研。

#include "plugin_config.hpp"

#include <fstream>
#include <sstream>

#include "nlohmann/json.hpp"

#include "plugin_internal.hpp"  // 日志封装

namespace sgs_plugin {

const char* const kConfigPath = "config/sanguosha.json";

namespace {

PluginConfig g_config{};   // 全局唯一配置实例
bool g_loaded = false;

// 版本门禁缺省值（方案书 4.2：缺字段走缺省，非法值才 FATAL）。
const char* const kDefaultMinClientVersion = "1.0.0";

// 从 JSON 根节点读取 bool 字段；缺失或类型错误返回 def 并（当 warn 时）记日志。
bool read_bool(const nlohmann::json& root, const char* key, bool def) {
    auto it = root.find(key);
    if (it == root.end() || it->is_null()) {
        return def;  // 缺字段：静默取缺省
    }
    if (!it->is_boolean()) {
        log_warn("config: '%s' is not a boolean, fallback to default (%s)",
                 key, def ? "true" : "false");
        return def;
    }
    return it->get<bool>();
}

// 读取版本串字段：缺失 → 缺省串；**非法（非严格 SemVer）→ FATAL 终止进程**。
// 返回已解析的 SemVer；失败时进程已在函数内终止，不返回。
// ★fail-fast 依据（方案书 4.2）：门槛配错意味着所有客户端都会被错误地
//   放行或拒绝，属于"配置错误必须中止启动"，不能用缺省值掩盖。
sgs::SemVer read_version_field(const nlohmann::json& node, const char* key,
                               const char* default_str) {
    std::string raw = default_str;
    auto it = node.find(key);
    if (it != node.end() && !it->is_null()) {
        if (!it->is_string()) {
            // 类型错误：同为"非法值"，走 FATAL（与非法串一致处理）。
            log_fatal("config: version.%s is not a string -> abort (fail-fast)",
                      key);
            return sgs::SemVer{};  // 不可达：FATAL 已终止进程
        }
        raw = it->get<std::string>();
    }
    sgs::SemVer v = sgs::semver_parse(raw.c_str());
    if (!v.has_value) {
        log_fatal(
            "config: version.%s = '%s' is not a valid SemVer 2.0.0 string -> "
            "abort (fail-fast)",
            key, raw.c_str());
        return sgs::SemVer{};  // 不可达
    }
    return v;
}

}  // namespace

const PluginConfig& load_config(std::string* err) {
    if (err != nullptr) {
        err->clear();
    }

    // 每次调用都重置为缺省，保证"失败→兜底"语义一致（不残留旧值）。
    g_config = PluginConfig{};
    g_loaded = true;

    std::ifstream ifs(kConfigPath, std::ios::binary);
    if (!ifs.is_open()) {
        // 文件缺失：WARN + 缺省兜底，正常启动（方案书 3.3）。
        if (err != nullptr) {
            *err = std::string("config file not found: ") + kConfigPath;
        }
        log_warn("config file '%s' not found; using defaults (debug_tools=false)",
                 kConfigPath);
        return g_config;
    }

    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string text = oss.str();

    nlohmann::json root = nlohmann::json::object();
    try {
        // 数据文件允许 // 与 /* */ 注释（方案书 8.2：解析一律传 ignore_comments=true）。
        root = nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/true,
                                     /*ignore_comments=*/true);
    } catch (const std::exception& e) {
        if (err != nullptr) {
            *err = std::string("invalid JSON in ") + kConfigPath + ": " + e.what();
        }
        log_warn("config file '%s' is not valid JSON (%s); using defaults",
                 kConfigPath, e.what());
        return g_config;
    }

    if (!root.is_object()) {
        if (err != nullptr) {
            *err = std::string("config root is not an object: ") + kConfigPath;
        }
        log_warn("config root is not a JSON object; using defaults");
        return g_config;
    }

    g_config.debug_tools = read_bool(root, "debug_tools", false);

    // ---- 版本门禁（S1，方案书 4.2）----
    // 缺整个 version 段 → 全部取缺省（1.0.0 / reject_prerelease=true）。
    // 缺单个键 → 该键取缺省。出现非法串 → FATAL 终止（read_version_field）。
    nlohmann::json version_node = nlohmann::json::object();
    auto vit = root.find("version");
    if (vit != root.end() && vit->is_object()) {
        version_node = *vit;
    } else if (vit != root.end() && !vit->is_null()) {
        log_warn("config: 'version' is not an object, fallback to defaults");
    }

    g_config.version.min_client_version_str = kDefaultMinClientVersion;
    g_config.version.min_client_version_beta_str = kDefaultMinClientVersion;
    if (vit != root.end() && vit->is_object()) {
        auto mit = version_node.find("min_client_version");
        if (mit != version_node.end() && mit->is_string()) {
            g_config.version.min_client_version_str = mit->get<std::string>();
        }
        auto bit = version_node.find("min_client_version_beta");
        if (bit != version_node.end() && bit->is_string()) {
            g_config.version.min_client_version_beta_str = bit->get<std::string>();
        }
    }
    g_config.version.min_client_version = read_version_field(
        version_node, "min_client_version", kDefaultMinClientVersion);
    g_config.version.min_client_version_beta = read_version_field(
        version_node, "min_client_version_beta", kDefaultMinClientVersion);
    g_config.version.reject_prerelease =
        read_bool(version_node, "reject_prerelease", true);

    // ---- 昵称与敏感词（S2，方案书 5.2 / 5.3）----
    // 全部走缺省兜底：缺段、缺键、类型错误都取缺省并 WARN，不 FATAL。
    nlohmann::json nick_node = nlohmann::json::object();
    auto nit = root.find("nickname");
    if (nit != root.end() && nit->is_object()) {
        nick_node = *nit;
    } else if (nit != root.end() && !nit->is_null()) {
        log_warn("config: 'nickname' is not an object, fallback to defaults");
    }

    // 冷却天数：必须 >= 0；负数或超范围取缺省 7。
    auto cit = nick_node.find("change_cooldown_days");
    if (cit != nick_node.end() && cit->is_number_integer()) {
        int64_t d = cit->get<int64_t>();
        if (d >= 0 && d <= 3650) {
            g_config.nickname.change_cooldown_days = static_cast<int32_t>(d);
        } else {
            log_warn("config: nickname.change_cooldown_days=%lld out of range "
                     "[0,3650], fallback to 7",
                     static_cast<long long>(d));
        }
    }

    auto fit = nick_node.find("filter_words_file");
    if (fit != nick_node.end() && fit->is_string()) {
        g_config.nickname.filter_words_file = fit->get<std::string>();
    }
    auto rit = nick_node.find("registry_file");
    if (rit != nick_node.end() && rit->is_string()) {
        g_config.nickname.registry_file = rit->get<std::string>();
    }
    auto rcit = nick_node.find("registry_cron");
    if (rcit != nick_node.end() && rcit->is_string()) {
        g_config.nickname.registry_cron = rcit->get<std::string>();
    }
    auto hit = nick_node.find("hot_reload_ms");
    if (hit != nick_node.end() && hit->is_number_integer()) {
        int64_t ms = hit->get<int64_t>();
        if (ms >= 1000 && ms <= 3600000) {
            g_config.nickname.hot_reload_ms = static_cast<int32_t>(ms);
        } else {
            log_warn("config: nickname.hot_reload_ms=%lld out of range "
                     "[1000,3600000], fallback to 60000",
                     static_cast<long long>(ms));
        }
    }

    // ---- 公告（S3，方案书 6.1）----
    // 同 nickname 原则：缺段/缺键/类型错误一律取缺省并 WARN，不 FATAL。
    nlohmann::json ann_node = nlohmann::json::object();
    // 房间配置（S4）：rooms_file / defaults_file
    auto rmit = root.find("room");
    if (rmit != root.end() && rmit->is_object()) {
        auto rf = rmit->find("rooms_file");
        if (rf != rmit->end() && rf->is_string()) {
            g_config.room.rooms_file = rf->get<std::string>();
        }
        auto df = rmit->find("defaults_file");
        if (df != rmit->end() && df->is_string()) {
            g_config.room.defaults_file = df->get<std::string>();
        }
        // ★S6（8.8 回合上限）：缺键/类型错误/越界一律取缺省 100 并 WARN，不 FATAL。
        auto mr = rmit->find("max_rounds");
        if (mr != rmit->end() && mr->is_number_integer()) {
            const int64_t v = mr->get<int64_t>();
            if (v > 0 && v <= 10000) {
                g_config.room.max_rounds = static_cast<int>(v);
            } else {
                log_warn("config: room.max_rounds=%lld out of range (0,10000], "
                         "fallback to 100", static_cast<long long>(v));
            }
        }
    }

    // ---- AI（S6，方案书 9.3 / 9.4）----
    // 同 nickname / announcements 口径：缺段、缺键、类型错误一律取缺省并 WARN，不 FATAL。
    auto ai_it = root.find("ai");
    if (ai_it != root.end() && ai_it->is_object()) {
        auto awf = ai_it->find("weights_file");
        if (awf != ai_it->end() && awf->is_string()) {
            g_config.ai.weights_file = awf->get<std::string>();
        }
        auto acf = ai_it->find("cooperation_file");
        if (acf != ai_it->end() && acf->is_string()) {
            g_config.ai.cooperation_file = acf->get<std::string>();
        }
        auto abm = ai_it->find("decision_budget_ms");
        if (abm != ai_it->end() && abm->is_number_integer()) {
            int64_t ms = abm->get<int64_t>();
            if (ms >= 1 && ms <= 200) {
                g_config.ai.decision_budget_ms = static_cast<int32_t>(ms);
            } else {
                log_warn("config: ai.decision_budget_ms=%lld out of range [1,200], "
                         "fallback to 25", static_cast<long long>(ms));
            }
        }
    } else if (ai_it != root.end() && !ai_it->is_null()) {
        log_warn("config: 'ai' is not an object, fallback to defaults");
    }

    // ---- 积分规则（S7，方案书 10.1）----
    // 同前：缺段/缺键/类型错误一律取缺省并 WARN，不 FATAL。
    // ★首版默认按方案书 10.1 的 JSON 给出，避免"配置缺失导致全 0 分"这类静默故障。
    auto sr_it = root.find("score_rules");
    if (sr_it != root.end() && sr_it->is_object()) {
        // ★动态键：遍历 score_rules 下**所有**键，而不是固定三组。
        //   新增玩法模式时只需在此处增键 + rooms.json 的 GameMode 引用即可。
        ScoreRulesConfig& src = g_config.score_rules;
        // ★先解析 identity_normal 作为"基准种子"，再解析其余键。
        //   nlohmann json object 默认按 key 排序遍历（std::map），
        //   新增键可能排在 identity_normal 之前（如 identity_2v2 < identity_arena
        //   < identity_normal）；若直接就地取种子，新键会拿到**代码缺省值**
        //   而不是配置里 identity_normal 的值 —— 运维改了 normal 却对新键不生效，
        //   与"配置驱动"相悖。故先定基准再解析其余。
        auto normal_it = sr_it->find("identity_normal");
        if (normal_it != sr_it->end() && normal_it->is_object()) {
            ScoreRuleSet& dstN = src.by_key["identity_normal"];
            dstN = src.normal;
            auto rdN = [&](const char* k, int32_t* out) {
                auto it = normal_it->find(k);
                if (it != normal_it->end() && it->is_number_integer()) {
                    const int64_t v = it->get<int64_t>();
                    if (v >= -1000000 && v <= 1000000) *out = static_cast<int32_t>(v);
                }
            };
            auto enN = normal_it->find("enabled");
            if (enN != normal_it->end() && enN->is_boolean()) dstN.enabled = enN->get<bool>();
            rdN("win", &dstN.win);   rdN("lose", &dstN.lose);
            rdN("spy_win", &dstN.spy_win); rdN("spy_lose", &dstN.spy_lose);
            rdN("base", &dstN.base); rdN("floor", &dstN.floor);
            auto flN = normal_it->find("flee");
            if (flN != normal_it->end() && flN->is_string()) dstN.flee = flN->get<std::string>();
            src.normal = dstN;
        }
        for (auto git = sr_it->begin(); git != sr_it->end(); ++git) {
            if (!git.value().is_object()) continue;
            const std::string key = git.key();
            if (key == "identity_normal") continue;   // 已作为基准解析
            ScoreRuleSet def = src.normal;            // ★新键一律以 normal 配置为种子
            if      (key == "identity_arena") def = src.arena;
            else if (key == "identity_pve")   def = src.pve;
            ScoreRuleSet& dst0 = src.by_key[key];
            dst0 = def;
            ScoreRuleSet* const dst = &dst0;
            // 同步回内建三组引用，保证 rules_for_mode 回落链始终可用
            if      (key == "identity_normal") src.normal = def;
            else if (key == "identity_arena")  src.arena  = def;
            else if (key == "identity_pve")    src.pve    = def;
            auto rd_int = [&](const char* k, int32_t* out) {
                auto it = git->find(k);
                if (it != git->end() && it->is_number_integer()) {
                    const int64_t v = it->get<int64_t>();
                    if (v >= -1000000 && v <= 1000000) {
                        *out = static_cast<int32_t>(v);
                    } else {
                        log_warn("config: score_rules.%s.%s=%lld out of range, "
                                 "keep %d", key.c_str(), k, static_cast<long long>(v), *out);
                    }
                }
            };
            auto en = git->find("enabled");
            if (en != git->end() && en->is_boolean()) {
                dst->enabled = en->get<bool>();
            }
            rd_int("win",      &dst->win);
            rd_int("lose",     &dst->lose);
            rd_int("spy_win",  &dst->spy_win);
            rd_int("spy_lose", &dst->spy_lose);
            rd_int("base",     &dst->base);
            rd_int("floor",    &dst->floor);
            auto fl = git->find("flee");
            if (fl != git->end() && fl->is_string()) {
                dst->flee = fl->get<std::string>();
                // ★B-5：当前仅支持 "lose"，配成别的值不能静默生效。
                if (dst->flee != "lose") {
                    log_warn("config: score_rules.%s.flee='%s' unsupported "
                             "(only 'lose' is supported), fallback to 'lose'",
                             key.c_str(), dst->flee.c_str());
                    dst->flee = "lose";
                }
            }
            // 回写内建三组（by_key 与 normal/arena/pve 保持一致）
            if      (key == "identity_normal") src.normal = *dst;
            else if (key == "identity_arena")  src.arena  = *dst;
            else if (key == "identity_pve")    src.pve    = *dst;
        }
        // 未出现在配置里的内建键也要进表，保证回落链完整
        if (src.by_key.find("identity_normal") == src.by_key.end())
            src.by_key["identity_normal"] = src.normal;
        if (src.by_key.find("identity_arena") == src.by_key.end())
            src.by_key["identity_arena"] = src.arena;
        if (src.by_key.find("identity_pve") == src.by_key.end())
            src.by_key["identity_pve"] = src.pve;
    } else if (sr_it != root.end() && !sr_it->is_null()) {
        log_warn("config: 'score_rules' is not an object, fallback to defaults");
    }
    // ★PVE 的 enabled=false 是**固定语义**（人机绝不产生积分），
    //   配置若写成 true 也强制改回 false 并 WARN——避免运维误配导致人机刷分。
    if (g_config.score_rules.pve.enabled) {
        log_warn("config: score_rules.identity_pve.enabled=true is invalid "
                 "(PVE must not score); forced to false");
        g_config.score_rules.pve.enabled = false;
    }

    // ---- 排行榜（S7，方案书 10.2）----
    auto lb_it = root.find("leaderboard");
    if (lb_it != root.end() && lb_it->is_object()) {
        LeaderboardConfig& lb = g_config.leaderboard;
        auto rd_str = [&](const char* k, std::string* out) {
            auto it = lb_it->find(k);
            if (it != lb_it->end() && it->is_string()) *out = it->get<std::string>();
        };
        auto rd_i32 = [&](const char* k, int32_t lo, int32_t hi, int32_t* out) {
            auto it = lb_it->find(k);
            if (it != lb_it->end() && it->is_number_integer()) {
                const int64_t v = it->get<int64_t>();
                if (v >= lo && v <= hi) {
                    *out = static_cast<int32_t>(v);
                } else {
                    log_warn("config: leaderboard.%s=%lld out of range [%d,%d], "
                             "keep %d", k, static_cast<long long>(v), lo, hi, *out);
                }
            }
        };
        rd_str("board_name", &lb.board_name);
        rd_i32("max_size", 0, 10000000, &lb.max_size);
        rd_i32("top_n", 1, 1000, &lb.top_n);
        rd_i32("surrounding", 0, 100, &lb.surrounding);
        rd_i32("etag_throttle_ms", 0, 3600000, &lb.etag_throttle_ms);
        rd_str("snapshot_cron", &lb.snapshot_cron);
        rd_i32("recon_batch", 1, 10000, &lb.recon_batch);
        rd_i32("recon_timer_ms", 1, 5000, &lb.recon_timer_ms);
        auto re = lb_it->find("recon_enabled");
        if (re != lb_it->end() && re->is_boolean()) {
            lb.recon_enabled = re->get<bool>();
        }
        auto rm = lb_it->find("refresh_push_msg");
        if (rm != lb_it->end() && rm->is_number_integer()) {
            const int64_t v = rm->get<int64_t>();
            if (v >= 0x1000 && v <= 0xFFFF) {
                lb.refresh_push_msg = static_cast<uint16_t>(v);
            } else {
                log_warn("config: leaderboard.refresh_push_msg=%lld out of "
                         "0x1000-0xFFFF, keep 0x1062", static_cast<long long>(v));
            }
        }
    } else if (lb_it != root.end() && !lb_it->is_null()) {
        log_warn("config: 'leaderboard' is not an object, fallback to defaults");
    }

    auto ait = root.find("announcements");
    if (ait != root.end() && ait->is_object()) {
        ann_node = *ait;
    } else if (ait != root.end() && !ait->is_null()) {
        log_warn("config: 'announcements' is not an object, fallback to defaults");
    }

    auto afit = ann_node.find("file");
    if (afit != ann_node.end() && afit->is_string()) {
        g_config.announcements.file = afit->get<std::string>();
    }
    auto amit = ann_node.find("max_items");
    if (amit != ann_node.end() && amit->is_number_integer()) {
        int64_t v = amit->get<int64_t>();
        if (v > 0 && v <= 1000) {
            g_config.announcements.max_items = static_cast<int32_t>(v);
        } else {
            log_warn("config: announcements.max_items=%lld out of range (0,1000], "
                     "fallback to 50", static_cast<long long>(v));
        }
    }
    auto acit = ann_node.find("max_content_chars");
    if (acit != ann_node.end() && acit->is_number_integer()) {
        int64_t v = acit->get<int64_t>();
        if (v > 0 && v <= 100000) {
            g_config.announcements.max_content_chars = static_cast<int32_t>(v);
        } else {
            log_warn("config: announcements.max_content_chars=%lld out of range "
                     "(0,100000], fallback to 4096", static_cast<long long>(v));
        }
    }

    // ★服务端定时横幅（0x1023）：缺省关闭，不配置就不主动下发。
    auto bit = root.find("banner");
    if (bit != root.end() && bit->is_object()) {
        const auto& bn = *bit;
        auto enabled_it = bn.find("enabled");
        if (enabled_it != bn.end() && enabled_it->is_boolean()) {
            g_config.banner.enabled = enabled_it->get<bool>();
        }
        auto cron_it = bn.find("cron");
        if (cron_it != bn.end() && cron_it->is_string()) {
            g_config.banner.cron = cron_it->get<std::string>();
        }
        auto text_it = bn.find("text");
        if (text_it != bn.end() && text_it->is_string()) {
            g_config.banner.text = text_it->get<std::string>();
        }
        auto dur_it = bn.find("duration_sec");
        if (dur_it != bn.end() && dur_it->is_number_integer()) {
            int64_t v = dur_it->get<int64_t>();
            if (v > 0 && v <= 3600) {
                g_config.banner.duration_sec = static_cast<int32_t>(v);
            } else {
                log_warn("config: banner.duration_sec=%lld out of range (0,3600], "
                         "fallback to 60", static_cast<long long>(v));
            }
        }
        auto rep_it = bn.find("repeat");
        if (rep_it != bn.end() && rep_it->is_number_integer()) {
            int64_t v = rep_it->get<int64_t>();
            if (v >= 1 && v <= 10) {
                g_config.banner.repeat = static_cast<int32_t>(v);
            } else {
                log_warn("config: banner.repeat=%lld out of range [1,10], "
                         "fallback to 3", static_cast<long long>(v));
            }
        }
        auto spd_it = bn.find("speed_px_s");
        if (spd_it != bn.end() && spd_it->is_number_integer()) {
            int64_t v = spd_it->get<int64_t>();
            if (v >= 20 && v <= 400) {
                g_config.banner.speed_px_s = static_cast<int32_t>(v);
            } else {
                log_warn("config: banner.speed_px_s=%lld out of range [20,400], "
                         "fallback to 90", static_cast<long long>(v));
            }
        }
        // 超长正文按 512 码点截断（横幅只有一行，长文没有可读性；
        // 截断必须落在 UTF-8 码点边界，不能切断多字节序列）
        {
            std::string& s = g_config.banner.text;
            size_t i = 0, cps = 0;
            while (i < s.size() && cps < 512) {
                const unsigned char c = static_cast<unsigned char>(s[i]);
                size_t adv = 1;
                if ((c & 0xE0) == 0xC0) adv = 2;
                else if ((c & 0xF0) == 0xE0) adv = 3;
                else if ((c & 0xF8) == 0xF0) adv = 4;
                i += std::min(adv, s.size() - i);
                ++cps;
            }
            if (i < s.size()) {
                log_warn("config: banner.text exceeds 512 chars, truncated");
                s.erase(i);
            }
        }
        if (g_config.banner.enabled
                && (g_config.banner.cron.empty() || g_config.banner.text.empty())) {
            log_warn("config: banner.enabled=true but cron/text empty, banner disabled");
            g_config.banner.enabled = false;
        }
    } else if (bit != root.end() && !bit->is_null()) {
        log_warn("config: 'banner' is not an object, fallback to defaults");
    }

    log_info("config loaded from '%s' (debug_tools=%s, min_client_version=%s, "
             "reject_prerelease=%s, min_client_version_beta=%s, "
             "cooldown_days=%d, filter_words=%s, announcements=%s)",
             kConfigPath, g_config.debug_tools ? "true" : "false",
             g_config.version.min_client_version_str.c_str(),
             g_config.version.reject_prerelease ? "true" : "false",
             g_config.version.min_client_version_beta_str.c_str(),
             g_config.nickname.change_cooldown_days,
             g_config.nickname.filter_words_file.c_str(),
             g_config.announcements.file.c_str());
    return g_config;
}

const PluginConfig& config() {
    if (!g_loaded) {
        // 防御：未显式加载时返回全缺省，不触发 I/O（禁止在钩子内读文件）。
        return g_config;
    }
    return g_config;
}

}  // namespace sgs_plugin
