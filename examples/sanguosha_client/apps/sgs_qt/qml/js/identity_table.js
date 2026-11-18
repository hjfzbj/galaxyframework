// qml/js/identity_table.js —— 身份配比纯展示镜像表（UI 方案书 5.5.1 / G-13）
//
// ★数据源：总体方案书 7.5 官方配置表 = 插件 config/sanguosha_rooms.json::identity_table。
//   当前客户端 sgs_core/data/ 没有这份文件（G-13 已核对），故本期用本文件做**纯展示镜像**。
// ★只做展示展开，禁止做任何规则判断（不推断、不预测、不对应座位号、不泄露 role）。
// ★差集纪律（2.5）：check_s10_ch5.py 的 A-03 会枚举插件 identity_table 与本表键集合求差集，
//   差集非空即 FAIL——插件加减人数档位时必须同步本表。
// ★顺序固定 主 → 忠 → 内 → 反（5.5.1），与座位号无关。
.pragma library

// seat_count → { lord, loyal, spy, rebel }（7.5 官方配比）
var identityTable = {
    3: { lord: 1, loyal: 0, spy: 1, rebel: 1 },
    4: { lord: 1, loyal: 1, spy: 1, rebel: 1 },
    5: { lord: 1, loyal: 1, spy: 1, rebel: 2 },
    6: { lord: 1, loyal: 1, spy: 1, rebel: 3 },
    7: { lord: 1, loyal: 2, spy: 1, rebel: 3 },
    8: { lord: 1, loyal: 2, spy: 1, rebel: 4 }
};

// sgs::RoleId：LORD=0 LOYAL=1 REBEL=2 SPY=3（RoleBadge.qml 同口径）
var LORD = 0, LOYAL = 1, REBEL = 2, SPY = 3;

// seat_count → 有序 roleId 数组（主→忠→内→反 展开，供 RoleBadge 逐个渲染）
// 未知人数档位返回空数组（不编造配比）。
function composition(seatCount) {
    var row = identityTable[Number(seatCount)];
    if (!row) return [];
    var out = [];
    var i;
    for (i = 0; i < row.lord; ++i) out.push(LORD);
    for (i = 0; i < row.loyal; ++i) out.push(LOYAL);
    for (i = 0; i < row.spy; ++i) out.push(SPY);
    for (i = 0; i < row.rebel; ++i) out.push(REBEL);
    return out;
}

// hover 提示（5.5.1）："本局共 N 人：主公 1、忠臣 2、内奸 1、反贼 4"
function summary(seatCount) {
    var row = identityTable[Number(seatCount)];
    if (!row) return "本局共 " + Number(seatCount) + " 人";
    return "本局共 " + Number(seatCount) + " 人：主公 " + row.lord
         + "、忠臣 " + row.loyal + "、内奸 " + row.spy + "、反贼 " + row.rebel;
}

// A-03 差集判据用：返回键集合（升序字符串数组），check 脚本与插件 identity_table 比对
function seatKeys() {
    var ks = [];
    for (var k in identityTable) ks.push(String(k));
    ks.sort();
    return ks;
}
