pragma Singleton
// qml/theme/SgsIcons.qml —— 自绘图标字符表（UI 方案书 3.3 / 3.6 禁止位图图标的统一出口）
//
// ★只用「字体字符 + 自绘 Shape」，不产生任何位图（V3-1 / V3-17）。
// ★本文件只返回**字符/文本/布尔**，不返回颜色 —— 取色一律由调用方走 SgsTheme.color.*，
//   避免 SgsIcons 与 SgsTheme 两个单例互相 import 造成解析环。
import QtQml 2.15

QtObject {
    // ---- 花色：字体字符（U+2660/2665/2663/2666）----
    readonly property string spade: "\u2660"
    readonly property string heart: "\u2665"
    readonly property string club: "\u2663"
    readonly property string diamond: "\u2666"

    // sgs::Suit { SPADE=0, HEART=1, CLUB=2, DIAMOND=3, NONE=255 }
    function suitGlyph(suit) {
        switch (suit) {
            case 0: return spade;
            case 1: return heart;
            case 2: return club;
            case 3: return diamond;
            default: return "";
        }
    }
    function suitIsRed(suit) { return suit === 1 || suit === 3; }
    function suitName(suit) {
        switch (suit) {
            case 0: return "黑桃";
            case 1: return "红桃";
            case 2: return "梅花";
            case 3: return "方片";
            default: return "";
        }
    }

    // sgs::Rank { NONE=0, A=1, R2..R10=2..10, J=11, Q=12, K=13 }
    function rankText(rank) {
        switch (rank) {
            case 0: return "";
            case 1: return "A";
            case 11: return "J";
            case 12: return "Q";
            case 13: return "K";
            default: return rank >= 2 && rank <= 10 ? String(rank) : "";
        }
    }

    // ---- 八卦（U+2630–U+2637）：乾兑离震巽坎艮坤 ----
    readonly property var baguaGlyphs: ["\u2630", "\u2631", "\u2632", "\u2633",
                                        "\u2634", "\u2635", "\u2636", "\u2637"]
    function baguaGlyph(index) {
        return (index >= 0 && index < 8) ? baguaGlyphs[index] : baguaGlyphs[0];
    }

    // ---- 判定成败（字体字符，非图标）----
    readonly property string check: "\u2713"
    readonly property string cross: "\u2717"

    // ---- 势力字：sgs::Kingdom { SHU=0, WU=1, WEI=2, QUN=3, JIN=4, DEMON=5 } ----
    function kingdomGlyph(k) {
        switch (k) {
            case 0: return "蜀";
            case 1: return "吴";
            case 2: return "魏";
            case 3: return "群";
            case 4: return "晋";
            case 5: return "神";
            default: return "";
        }
    }

    // ---- 身份字：sgs::RoleId { LORD=0, LOYAL=1, REBEL=2, SPY=3, UNKNOWN=255 } ----
    function roleGlyph(role) {
        switch (role) {
            case 0: return "主";
            case 1: return "忠";
            case 2: return "反";
            case 3: return "内";
            default: return "？";
        }
    }
    function roleName(role) {
        switch (role) {
            case 0: return "主公";
            case 1: return "忠臣";
            case 2: return "反贼";
            case 3: return "内奸";
            default: return "未知";
        }
    }

    // ---- 卡牌类型：sgs::CardType 8 值 ----
    function cardTypeName(t) {
        switch (t) {
            case 0: return "基本牌";
            case 1: return "延时锦囊";
            case 2: return "锦囊牌";
            case 3: return "武器";
            case 4: return "防具";
            case 5: return "进攻马";
            case 6: return "防御马";
            case 7: return "宝物";
            default: return "";
        }
    }
    // 归并到主题色 4 组（basic / trick / delay / equip）
    function cardTypeColorKey(t) {
        switch (t) {
            case 0: return "basic";
            case 1: return "delay";
            case 2: return "trick";
            case 3:
            case 4:
            case 5:
            case 6:
            case 7: return "equip";
            default: return "basic";
        }
    }
    function isEquipment(t) { return t >= 3 && t <= 7; }
    function isWeapon(t) { return t === 3; }

    // ---- 阶段：sgs::Phase { 0 准备 1 判定 2 摸牌 3 出牌 4 弃牌 5 结束 255 跳过 } ----
    function phaseName(p) {
        switch (p) {
            case 0: return "准备";
            case 1: return "判定";
            case 2: return "摸牌";
            case 3: return "出牌";
            case 4: return "弃牌";
            case 5: return "结束";
            case 255: return "跳过";
            default: return "";
        }
    }
    readonly property int phaseCount: 6

    // ---- 状态标记字形（Shape 自绘为主，这里给出可叠加的提示字符）----
    readonly property string markTied: "\u25C6"      // 横置（旋转菱形）
    readonly property string markFlipped: "\u25A0"   // 翻面（背面纹）
    readonly property string markTrustee: "\u2699"   // 托管（齿轮）
    readonly property string markOffline: "\u26A0"   // 离线（断链替代符）
    readonly property string markFled: "\u2192"      // 逃跑
    readonly property string markDying: "\u2665"     // 濒死

    // 状态标记的固定排列顺序（3.2 StatusMarks「按固定顺序排列」）
    readonly property var markOrder: ["tied", "flipped", "trustee", "offline", "fled"]
    function markGlyph(name) {
        switch (name) {
            case "tied": return markTied;
            case "flipped": return markFlipped;
            case "trustee": return markTrustee;
            case "offline": return markOffline;
            case "fled": return markFled;
            default: return "";
        }
    }
    function markName(name) {
        switch (name) {
            case "tied": return "横置";
            case "flipped": return "翻面";
            case "trustee": return "托管";
            case "offline": return "离线";
            case "fled": return "逃跑";
            default: return "";
        }
    }

    // ---- 判定区中文首字（3.2 JudgeMark：由 nameCn 取首字，禁止按 code 硬编码图标）----
    function judgeHead(nameCn) {
        var s = String(nameCn || "");
        return s.length > 0 ? s.charAt(0) : "";
    }
}
