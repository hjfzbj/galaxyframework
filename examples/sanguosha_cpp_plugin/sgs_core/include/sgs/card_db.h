// sgs_core/include/sgs/card_db.h —— 卡牌库（方案书 8.2 / 8.3）
//
// ★sgs_core 不做 I/O：由调用方读入 JSON 文本后传入（8.2 数据加载接口）。
// ★解析一律 nlohmann + ignore_comments=true（数据文件允许 // 与 /* */）。
#pragma once
#include <string>
#include <vector>
#include "sgs/card.h"

namespace sgs {

// 传入 cards_standard.json 文本；失败返回 false 并填 err。
// 数据按"标准版 + EX"共 108 张落表（L1 对账脚本逐条核对，见 8.13）。
bool load_card_db(const std::string& json_utf8, std::string* err);

// 卡牌/武将运行时索引整理（load_*_db 之后调用）。
void init_game_data();

// 查询
const CardSpec* card_spec(CardId id);
std::vector<CardId> all_card_ids();
std::size_t         card_db_size();
// 按包构建牌堆（packs 如 {"standard","standard_ex"}）
std::vector<CardId> build_deck(const std::vector<std::string>& packs);

}  // namespace sgs
