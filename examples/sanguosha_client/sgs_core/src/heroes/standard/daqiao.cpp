// sgs_core/src/heroes/standard/daqiao.cpp —— 标准包武将技能：daqiao
//
// ★8.16.3 目录规范：一个武将一个文件，文件名 = heroes_standard.json 的 hero_id，
//   与数据条目一一对应（可机械对账：每个 hero_id 必须有 register_hero_<id>）。
// ★技能归属判定契约（S5.4a 审查 A1）：fire_timing 会把 src_seat 改写为技能拥有者，
//   "事件主体"（伤害来源/牌移动主体/使用者/被判定者）必须显式用 c.event_src_seat
//   判定，否则技能会对错人。
#include "_common.h"

namespace sgs {

void register_hero_daqiao() {
    {
        // ---------- 【国色】（大乔）：方片牌当【乐不思蜀】 ----------
        // 权威：牌面"你可以将一张方片牌当【乐不思蜀】使用"。
        ViewAsDef v;
        v.id = "guose"; v.owner_hero = "daqiao";
        v.as_type = CardType::TRICK_DELAYED;
        v.as_name = static_cast<uint8_t>(TrickName::LEBUSISHU);
        v.need_cards = 1;
        v.filter.from_hand = true;
        // ★CardFilter 没有花色字段，必须用 card_test 表达"方片"
        v.card_test = [](const CardSpec& sp) { return is_diamond(sp); };
        register_viewas(v);

    }
    {
        // ---------- 【流离】（大乔）：成为【杀】的目标时，弃牌转移给攻击范围内他人 ----------
        // ★转移由 api_redirect_target 完成（引擎在 CardBecomingTarget 后应用）。
        skill("liuli", "流离", "daqiao", SkillKind::TRIGGERED, Timing::CardBecomingTarget,
              [](const EffectCtx& c) {
                  if (c.eng == nullptr || !c.src_alive()) return false;
                  // 成为目标者必须是自己
                  if (c.target_seat != c.src_seat) return false;
                  if (!ctx_is_sha(c)) return false;
                  const PlayerState* p = c.src();
                  return p != nullptr && !p->hand.empty();
              },
              [] {
                  Cost cs; cs.discard_n = 1; cs.discard_filter.from_hand = true; return cs;
              }(),
              {[](const EffectCtx& c) { return c.eng != nullptr && c.src_alive(); }},
              {[](EffectCtx& c) {
                  if (c.eng == nullptr) return false;
                  const GameStateData* d = c.data();
                  if (d == nullptr) return false;
                  // 转移给自己攻击范围内的一名其他角色
                  const int range = c.eng->api_attack_range(c.src_seat);
                  // ★S5.4（补齐）：转移目标由玩家指定（修复前固定取第一个范围内角色）。
                  const int want = c.second_targets.empty() ? -1 : c.second_targets.front();
                  for (const auto& p : d->players) {
                      if (!p.alive || p.seat == c.src_seat || p.seat == c.target_seat) continue;
                      if (c.eng->api_distance(c.src_seat, p.seat) > range) continue;
                      if (want >= 0 && p.seat != want) continue;
                      c.eng->api_redirect_target(p.seat);
                      return true;
                  }
                  return false;
              }},
              true, false,
              [](const EffectCtx& c, AskContext& ac) {
                  const GameStateData* d = c.data();
                  if (c.eng == nullptr || d == nullptr) return false;
                  const int range = c.eng->api_attack_range(c.src_seat);
                  std::vector<int> tg;
                  for (const auto& p : d->players) {
                      if (!p.alive || p.seat == c.src_seat || p.seat == c.target_seat) continue;
                      if (c.eng->api_distance(c.src_seat, p.seat) > range) continue;
                      tg.push_back(p.seat);
                  }
                  if (tg.empty()) return false;
                  ac.ask_type       = AskType::CHOOSE_TARGET;
                  ac.decider_seat   = c.src_seat;
                  ac.prompt         = "liuli";
                  ac.option_targets = tg;
                  ac.target_min     = 1;
                  ac.target_max     = 1;
                  return true;
              });
    }
}

}  // namespace sgs
