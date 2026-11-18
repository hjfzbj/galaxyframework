// sgs_core/src/heroes/standard/zhaoyun.cpp —— 标准包武将技能：zhaoyun
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_zhaoyun() {
    {
        // 【龙胆】赵云：①【杀】当【闪】 ②【闪】当【杀】
        //   ★必须注册**两条**：ViewAsDef 表达的是"一类牌 → 一个转化结果"，
        //     双向转化不是一个 def 能表达的。
        // ★H-22（S5 精审·登记）：数据文件 heroes_standard.json 里【龙胆】只有
        //   **一个**技能 id `longdan`，而实现侧必然是两条 ViewAsDef，故注册 id 为
        //   `longdan_shan` / `longdan_sha`（后缀 = 转化**结果**牌名）。
        //   二者是"一个技能、两个方向"的关系，**不是**两个独立技能。
        //   ★客户端按 JSON 的 `longdan` 做技能展示时必须按此映射表回连两条注册项，
        //     否则会出现"技能列表里有龙胆、但打不出闪当杀"或反之的假象。
        //   映射（权威登记，扩展包同款双向技沿用同一后缀约定）：
        //     longdan → { longdan_shan（杀当闪）, longdan_sha（闪当杀） }
        {
            ViewAsDef v;
            v.id = "longdan_shan"; v.owner_hero = "zhaoyun";
            v.as_type = CardType::BASIC;
            v.as_name = static_cast<uint8_t>(BasicName::SHAN);
            v.need_cards = 1;
            v.filter.from_hand = true;
            v.card_test = [](const CardSpec& sp) { return is_basic(sp, BasicName::SHA); };
            register_viewas(v);
        }
        {
            ViewAsDef v;
            v.id = "longdan_sha"; v.owner_hero = "zhaoyun";
            v.as_type = CardType::BASIC;
            v.as_name = static_cast<uint8_t>(BasicName::SHA);
            v.need_cards = 1;
            v.filter.from_hand = true;
            v.card_test = [](const CardSpec& sp) { return is_basic(sp, BasicName::SHAN); };
            register_viewas(v);
        }
    }
}

}  // namespace sgs
