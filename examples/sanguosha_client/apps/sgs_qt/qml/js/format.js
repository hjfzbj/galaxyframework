// qml/js/format.js —— 纯展示工具（UI 方案书 1.4 / 2.5）
//
// ★红线：只做字符串与时间格式化，**禁止任何规则判断**（不能用来算血量、算距离、算可出牌）。
.pragma library

// 昵称 / 房名超长省略（按 Unicode 码点截断，避免把汉字切成半个）
function ellipsis(text, maxChars) {
    var s = String(text === undefined || text === null ? "" : text);
    if (!maxChars || maxChars <= 0) return s;
    var chars = s.split("");
    if (chars.length <= maxChars) return s;
    return chars.slice(0, Math.max(0, maxChars - 1)).join("") + "…";
}

// epoch 毫秒 → 本地时间 HH:mm（2.5 第 6 条：对内 epoch、对外本地时间）
function hhmm(ms) {
    var n = Number(ms);
    if (!n) return "";
    var d = new Date(n);
    var h = d.getHours();
    var m = d.getMinutes();
    return (h < 10 ? "0" : "") + h + ":" + (m < 10 ? "0" : "") + m;
}

// 秒 → 「N s」（倒计时条与座位胶囊共用）
function seconds(ms) {
    var n = Number(ms);
    if (!n || n < 0) return "0 s";
    return Math.max(0, Math.ceil(n / 1000)) + " s";
}

// 0..1 → 百分比整数串（进度条文字）
function percent(ratio) {
    var v = Number(ratio);
    if (isNaN(v)) return "0%";
    return Math.round(Math.max(0, Math.min(1, v)) * 100) + "%";
}

// 房间 label 去掉 ";mode=" 子串（4.5.3：不透出协议细节）
function roomTitle(label) {
    var s = String(label === undefined || label === null ? "" : label);
    var i = s.indexOf(";mode=");
    if (i >= 0) s = s.substring(0, i);
    return s;
}

// 位次 1..8 → 汉字「N 号位」（4.5.4 顶行汉字位次）
var _cnNums = ["一", "二", "三", "四", "五", "六", "七", "八"];
function cnSeat(seat1Based) {
    var n = Number(seat1Based);
    return (n >= 1 && n <= _cnNums.length ? _cnNums[n - 1] : String(n)) + " 号位";
}
