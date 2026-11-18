// sgs_core/src/heroes/standard/register.cpp —— 标准包武将技能总入口
//
// ★8.16.3：包目录 skills/standard/ 对应 hero_packs 配置开关；
//   每个武将一个文件，本文件是唯一汇总入口（新增武将 = 加一行声明 + 一行调用）。
#include "_common.h"

namespace sgs {
void register_hero_liubei();
void register_hero_guanyu();
void register_hero_zhangfei();
void register_hero_zhugeliang();
void register_hero_zhaoyun();
void register_hero_machao();
void register_hero_huangyueying();
void register_hero_sunquan();
void register_hero_ganning();
void register_hero_lvmeng();
void register_hero_huanggai();
void register_hero_zhouyu();
void register_hero_daqiao();
void register_hero_luxun();
void register_hero_caocao();
void register_hero_simayi();
void register_hero_xiahoudun();
void register_hero_zhangliao();
void register_hero_xuchu();
void register_hero_guojia();
void register_hero_zhenji();
void register_hero_huatuo();
void register_hero_lvbu();
void register_hero_diaochan();
void register_hero_sunshangxiang();
void register_hero_huaxiong();
void register_hero_yuanzhu();

void register_heroes_standard() {
    register_hero_liubei();
    register_hero_guanyu();
    register_hero_zhangfei();
    register_hero_zhugeliang();
    register_hero_zhaoyun();
    register_hero_machao();
    register_hero_huangyueying();
    register_hero_sunquan();
    register_hero_ganning();
    register_hero_lvmeng();
    register_hero_huanggai();
    register_hero_zhouyu();
    register_hero_daqiao();
    register_hero_luxun();
    register_hero_caocao();
    register_hero_simayi();
    register_hero_xiahoudun();
    register_hero_zhangliao();
    register_hero_xuchu();
    register_hero_guojia();
    register_hero_zhenji();
    register_hero_huatuo();
    register_hero_lvbu();
    register_hero_diaochan();
    register_hero_sunshangxiang();
    register_hero_huaxiong();
    register_hero_yuanzhu();
}

}  // namespace sgs
