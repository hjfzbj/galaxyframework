// src/ai/sim/sgs_sim.cpp —— 离线压测可执行工具（方案书 9.3 / 8.14 S6a 行）
//
// ★定位：**独立可执行**，脱离服务器进程、不连网络、不经框架 SDK。
//   输入：命令行（或任务文件）给出的对局配置（座位数 / 局数 / 种子 / 档位）；
//   输出：每局摘要 + 汇总统计（平均/P50/P95/P99/峰值决策耗时、超时与降级次数、
//         死锁局数、能力触达清单），可落盘为 JSON 供黑盒脚本断言。
//
// ★白盒禁令（1.5 第 5 条 / 9.3）：本文件**不得** include `ai/core/decider.h`
//   后直接调 `AiDecider::decide()`；只调用 POD 进出的 `sgs_ai::run_one_game()`。
//   决策引擎本体由 `src/ai/core/sim_game.cpp` 持有——与在线人机房**同一份代码**。
//
// ★零第三方：只用标准库（JSON 报告手写，避免为工具引入额外依赖）。

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "ai/core/sim_game.h"
#include "ai/data_loader.h"

namespace {

struct Options {
    int      games     = 100;
    int      seats     = 5;
    uint64_t seed      = 20250927;
    int      profile   = 0;         // 0=pve 1=trustee 2=test 3=random（8.13-L5 随机走子器）
    double   skill_yes_rate = 0.0;  // random 档默认 0.5：随机发动技能的概率
    int32_t  budget_ms = 25;
    int      max_steps = 200000;
    int      max_rounds = 100;
    bool     quiet     = false;
    std::string cards;
    std::string heroes;
    std::string weights;
    std::string coop;
    std::string json_out;
    std::string touch_out;
    std::string log_out;      // test 档决策日志落盘（9.6：离线复现决策链）
};

void usage() {
    std::fprintf(stderr,
        "sgs_sim —— 三国杀 AI 离线压测（方案书 9.3）\n"
        "用法:\n"
        "  sgs_sim --cards <cards_standard.json> --heroes <heroes_standard.json>\n"
        "          [--weights ai_weights.json] [--coop ai_cooperation.json]\n"
        "          [--games N] [--seats 3|5|8] [--seed N] [--profile pve|trustee|test|random]\n"
        "          [--skill-yes-rate P]\n"
        "          [--budget-ms N] [--max-steps N] [--max-rounds N] [--json out.json] [--touch-out out.txt]\n"
        "          [--decision-log-out out.txt] [--quiet]\n"
        "默认数据文件（缺省时）: config/cards_standard.json / config/heroes_standard.json\n"
        "                        config/ai_weights.json / config/ai_cooperation.json\n");
}

bool read_file(const std::string& path, std::string* out) {
    if (path.empty() || out == nullptr) return false;
    std::ifstream f(path, std::ios::binary);
    if (!f.good()) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    *out = ss.str();
    return true;
}

std::string json_escape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (const char c : s) {
        switch (c) {
            case '"':  o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n";  break;
            case '\r': o += "\\r";  break;
            case '\t': o += "\\t";  break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c) & 0xFFu);
                    o += buf;
                } else {
                    o += c;
                }
        }
    }
    return o;
}

struct Percentiles {
    double avg_us = 0.0;
    long long p50_us = 0;
    long long p95_us = 0;
    long long p99_us = 0;
    long long max_us = 0;
};

Percentiles calc_percentiles(const std::array<std::uint64_t, 256>& hist,
                             std::uint64_t total, std::int64_t sum_us) {
    Percentiles p;
    // ★分母必须用**直方图样本数（sum(hist)）**，不能用 total(决策总数)。
    //   --profile random 下"是否发动技能"由走子器直接应答，不经过 AI、
    //   也**不记入直方图**（该路径没有 AI 耗时）。若拿 total 当分母，
    //   累计计数永远追不上 95%/99% 的目标位 → p95/p99 恒为 0，
    //   而 p50 只是恰好落在 0 号桶 → 出现"p50=500 但 p95=p99=0"的
    //   **数学上不可能**的组合（实测 avg_us=5.2 max_us=85 也印证：
    //   全部样本都在 0 号桶）。
    std::uint64_t samples = 0;
    for (std::uint64_t h : hist) samples += h;
    if (samples == 0) return p;
    (void)total;
    p.avg_us = static_cast<double>(sum_us) / static_cast<double>(samples);
    const std::uint64_t targets[3] = {
        (samples * 50 + 99) / 100,
        (samples * 95 + 99) / 100,
        (samples * 99 + 99) / 100
    };
    long long out[3] = {0, 0, 0};
    std::uint64_t cum = 0;
    int ti = 0;
    for (std::size_t b = 0; b < hist.size() && ti < 3; ++b) {
        cum += hist[b];
        while (ti < 3 && cum >= targets[ti]) {
            // 桶内取中值：桶 b 代表 [b*1000, (b+1)*1000) 微秒
            out[ti] = (b >= 255) ? (255 * 1000) : (static_cast<long long>(b) * 1000 + 500);
            ++ti;
        }
    }
    p.p50_us = out[0]; p.p95_us = out[1]; p.p99_us = out[2];
    for (std::size_t b = hist.size(); b-- > 0;) {
        if (hist[b] != 0) { p.max_us = static_cast<long long>(b) * 1000 + 1000; break; }
    }
    return p;
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    // ---- 参数解析（只认 --k v 形式，未知参数报错而不是静默忽略）----
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](void) -> std::string {
            if (i + 1 >= argc) { std::fprintf(stderr, "sgs_sim: missing value for %s\n", a.c_str()); std::exit(2); }
            return argv[++i];
        };
        if (a == "--games")          opt.games = std::stoi(next());
        else if (a == "--seats")     opt.seats = std::stoi(next());
        else if (a == "--seed")      opt.seed = std::stoull(next());
        else if (a == "--budget-ms") opt.budget_ms = static_cast<int32_t>(std::stoi(next()));
        else if (a == "--max-steps") opt.max_steps = std::stoi(next());
        else if (a == "--max-rounds") opt.max_rounds = std::stoi(next());
        else if (a == "--skill-yes-rate") opt.skill_yes_rate = std::stod(next());
        else if (a == "--profile") {
            const std::string v = next();
            opt.profile = (v == "trustee") ? 1
                        : ((v == "test") ? 2
                        : ((v == "random") ? 3 : 0));
            // ★8.13-L5 合法随机走子器：random 档默认对"是否发动技能"随机答是 50%。
            //   未显式给 --skill-yes-rate 时才填默认，避免覆盖用户显式设置。
            if (opt.profile == 3 && opt.skill_yes_rate <= 0.0) opt.skill_yes_rate = 0.5;
        }
        else if (a == "--cards")     opt.cards = next();
        else if (a == "--heroes")    opt.heroes = next();
        else if (a == "--weights")   opt.weights = next();
        else if (a == "--coop")      opt.coop = next();
        else if (a == "--json")      opt.json_out = next();
        else if (a == "--touch-out") opt.touch_out = next();
        else if (a == "--decision-log-out") opt.log_out = next();
        else if (a == "--quiet")     opt.quiet = true;
        else if (a == "--help" || a == "-h") { usage(); return 0; }
        else { std::fprintf(stderr, "sgs_sim: unknown arg %s\n", a.c_str()); usage(); return 2; }
    }
    if (opt.cards.empty())  opt.cards  = "config/cards_standard.json";
    if (opt.heroes.empty()) opt.heroes = "config/heroes_standard.json";
    if (opt.weights.empty()) opt.weights = "config/ai_weights.json";
    if (opt.coop.empty())    opt.coop    = "config/ai_cooperation.json";
    if (opt.seats < 3 || opt.seats > 8) {
        std::fprintf(stderr, "sgs_sim: --seats must be in [3,8]\n");
        return 2;
    }
    if (opt.games < 1) opt.games = 1;

    // ---- 数据加载 ----
    std::string ctext, htext, wtext, cotext;
    if (!read_file(opt.cards, &ctext)) {
        std::fprintf(stderr, "sgs_sim: cannot read cards file: %s\n", opt.cards.c_str());
        return 3;
    }
    if (!read_file(opt.heroes, &htext)) {
        std::fprintf(stderr, "sgs_sim: cannot read heroes file: %s\n", opt.heroes.c_str());
        return 3;
    }
    std::string derr;
    if (!sgs_ai::sim_load_data(ctext, htext, &derr)) {
        std::fprintf(stderr, "sgs_sim: load game data failed: %s\n", derr.c_str());
        return 3;
    }

    sgs_ai::AiWeights weights;
    sgs_ai::CooperationTable coop;
    {
        sgs_ai::LoadResult lr;
        if (read_file(opt.weights, &wtext)) {
            weights = sgs_ai::load_weights(wtext, &lr);
        } else {
            lr.error = "weights file not readable: " + opt.weights;
        }
        if (!lr.error.empty()) std::fprintf(stderr, "sgs_sim: [WARN] %s\n", lr.error.c_str());
        for (const auto& w : lr.warnings) std::fprintf(stderr, "sgs_sim: [WARN] %s\n", w.c_str());
        if (weights.card_value.empty()) weights.card_value = sgs_ai::kDefaultCardValue;
        for (int i = 0; i < sgs_ai::kWeightCount; ++i) {
            // ★B-8：与 AiDecider 构造同口径——按 present 判定，配置里的显式 0 照用
            if (!weights.present[i]) weights.w[i] = sgs_ai::kWeightDefaults[i];
        }
    }
    {
        sgs_ai::LoadResult lr;
        if (read_file(opt.coop, &cotext)) {
            coop = sgs_ai::load_cooperation(cotext, &lr);
        } else {
            lr.error = "cooperation file not readable: " + opt.coop;
        }
        if (!lr.error.empty()) std::fprintf(stderr, "sgs_sim: [WARN] %s\n", lr.error.c_str());
        for (const auto& w : lr.warnings) std::fprintf(stderr, "sgs_sim: [WARN] %s\n", w.c_str());
    }

    // ---- 批量对局 ----
    sgs_ai::SimOptions so;
    so.seats = opt.seats;
    so.profile = opt.profile;
    so.skill_yes_rate = opt.skill_yes_rate;
    so.budget_ms = opt.budget_ms;
    so.max_steps = opt.max_steps;
    // ★S6 四轮精审修复（B-3）：`--max-rounds` 此前**解析了但从不赋值**，
    //   恒用 SimOptions 默认值 100 —— usage() 宣称支持该参数，实际静默失效，
    //   想用不同回合上限做残局压测时拿不到效果（且无任何报错）。
    so.max_rounds = opt.max_rounds;
    so.collect_touch = !opt.touch_out.empty();
    so.collect_log   = !opt.log_out.empty();

    std::array<std::uint64_t, 256> hist{};
    std::map<std::string, int> touch_set;
    std::uint64_t tot_yesno = 0, tot_syes = 0, tot_srej = 0;
    // ★触达清单里"技能条目"的**去重计数**——这才是覆盖率本体：
    //   "43 个技能里到底覆盖了几个"，而不是"有没有出现过 skill 条目"。
    std::size_t tot_skill_touched = 0;
    std::uint64_t decisions = 0, timeouts = 0, degraded = 0;
    std::int64_t sum_us = 0, max_us = 0;
    int finished = 0, deadloop = 0, rejected = 0;
    std::vector<std::string> errors;
    std::vector<std::string> decision_log_all;

    for (int g = 0; g < opt.games; ++g) {
        so.seed = opt.seed + static_cast<std::uint64_t>(g);
        const sgs_ai::SimResult r = sgs_ai::run_one_game(weights, coop, so);
        if (r.finished) ++finished;
        if (r.deadloop) ++deadloop;
        if (r.rejected) ++rejected;
        decisions += r.decisions;
        timeouts  += r.timeouts;
        degraded  += r.degraded;
        sum_us    += r.sum_us;
        if (r.max_us > max_us) max_us = r.max_us;
        for (std::size_t b = 0; b < hist.size(); ++b) hist[b] += r.hist_ms[b];
        for (const auto& t : r.touched) touch_set[t] += 1;
        tot_yesno += r.yesno_asks; tot_syes += r.skill_yes; tot_srej += r.skill_yes_rej;
        if (so.collect_log) {
            for (const auto& line : r.log) {
                // 带上 seed 前缀，便于多局日志定位
                decision_log_all.push_back("seed=" + std::to_string(so.seed) + " " + line);
            }
        }
        if (!r.error.empty() && static_cast<int>(errors.size()) < 20) {
            errors.push_back("seed=" + std::to_string(so.seed) + ": " + r.error);
        }
        if (!opt.quiet) {
            std::printf("[sgs_sim] game %d/%d seed=%llu finished=%d steps=%d rounds=%d "
                        "decisions=%llu max_us=%lld fp=%llu winner_seat=%d\n",
                        g + 1, opt.games, static_cast<unsigned long long>(so.seed),
                        r.finished ? 1 : 0, r.steps, r.rounds,
                        static_cast<unsigned long long>(r.decisions),
                        static_cast<long long>(r.max_us),
                        static_cast<unsigned long long>(r.final_fp), r.winner_seat);
        }
    }

    // ★在**循环外**一次性统计：写在循环内会对累积 map 反复累加，结果虚高。
    for (const auto& kv : touch_set)
        if (kv.first.rfind("skill:", 0) == 0) ++tot_skill_touched;

    const auto pc = calc_percentiles(hist, decisions, sum_us);
    const bool ok = (finished == opt.games) && (deadloop == 0) && (rejected == 0);
    std::printf("[sgs_sim] RESULT games=%d seats=%d profile=%d finished=%d deadloop=%d rejected=%d "
                "decisions=%llu timeouts=%llu degraded=%llu avg_us=%.1f p50_us=%lld p95_us=%lld "
                "p99_us=%lld max_us=%lld touched=%zu skill_touched=%zu "
                "yesno=%llu skill_yes=%llu skill_yes_rej=%llu ok=%d\n",
                opt.games, opt.seats, opt.profile, finished, deadloop, rejected,
                static_cast<unsigned long long>(decisions),
                static_cast<unsigned long long>(timeouts),
                static_cast<unsigned long long>(degraded),
                pc.avg_us, pc.p50_us, pc.p95_us, pc.p99_us,
                static_cast<long long>(max_us),
                touch_set.size(),
                tot_skill_touched,
                static_cast<unsigned long long>(tot_yesno),
                static_cast<unsigned long long>(tot_syes),
                static_cast<unsigned long long>(tot_srej),
                ok ? 1 : 0);
    for (const auto& e : errors) std::printf("[sgs_sim] ERROR %s\n", e.c_str());

    // ---- test 档决策日志（9.6：供离线复现决策链）----
    if (!opt.log_out.empty()) {
        std::ofstream f(opt.log_out, std::ios::binary | std::ios::trunc);
        if (f.good()) {
            for (const auto& line : decision_log_all) f << line << "\n";
        }
    }

    // ---- 能力触达清单 ----
    if (!opt.touch_out.empty()) {
        std::ofstream f(opt.touch_out, std::ios::binary | std::ios::trunc);
        if (f.good()) {
            std::vector<std::pair<std::string, int>> v(touch_set.begin(), touch_set.end());
            std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) {
                return a.first < b.first;
            });
            for (const auto& kv : v) f << kv.second << "\t" << kv.first << "\n";
        }
    }

    // ---- JSON 报告 ----
    if (!opt.json_out.empty()) {
        std::ostringstream js;
        js << "{\n";
        js << "  \"games\": " << opt.games << ",\n";
        js << "  \"seats\": " << opt.seats << ",\n";
        js << "  \"profile\": \"" << (opt.profile == 1 ? "trustee" : (opt.profile == 2 ? "test" : "pve")) << "\",\n";
        js << "  \"budget_ms\": " << opt.budget_ms << ",\n";
        js << "  \"finished\": " << finished << ",\n";
        js << "  \"deadloop\": " << deadloop << ",\n";
        js << "  \"rejected\": " << rejected << ",\n";
        js << "  \"decisions\": " << decisions << ",\n";
        js << "  \"timeouts\": " << timeouts << ",\n";
        js << "  \"degraded\": " << degraded << ",\n";
        js << "  \"avg_us\": " << static_cast<long long>(pc.avg_us) << ",\n";
        js << "  \"p50_us\": " << pc.p50_us << ",\n";
        js << "  \"p95_us\": " << pc.p95_us << ",\n";
        js << "  \"p99_us\": " << pc.p99_us << ",\n";
        js << "  \"max_us\": " << max_us << ",\n";
        js << "  \"touched\": " << touch_set.size() << ",\n";
        js << "  \"ok\": " << (ok ? 1 : 0) << ",\n";
        js << "  \"errors\": [";
        for (std::size_t i = 0; i < errors.size(); ++i) {
            js << (i ? ", " : "") << "\"" << json_escape(errors[i]) << "\"";
        }
        js << "]\n}\n";
        std::ofstream f(opt.json_out, std::ios::binary | std::ios::trunc);
        if (!f.good()) {
            std::fprintf(stderr, "sgs_sim: cannot write json: %s\n", opt.json_out.c_str());
            return 4;
        }
        f << js.str();
    }

    return ok ? 0 : 1;
}
