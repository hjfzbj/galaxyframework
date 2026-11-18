// qml/js/layout.js —— 非对局页 / 对局页几何公式唯一实现（UI 方案书 4.5 / 4.5.5）
//
// ★为什么必须有这一个文件：4.5 与 4.5.5 的每一条都是 clamp 公式，
//   若各页面各写一遍，必然出现"同一个 margin 三处不一样"的分叉。
//   本文件是**纯函数库**（.pragma library），不含任何状态、不发协议、不判断规则。
// ★纪律：QML 页面禁止再写区域宽高字面量（V3-8a / 4.5.5 红线 1），
//   一律 Layout.xxx(W, H) 或 SgsTheme.size()/dp()。
.pragma library

// 设计基准视口与最小视口（4.5 / 4.5.5）
var BASE_W = 1280;
var BASE_H = 800;
var MIN_W = 1024;
var MIN_H = 640;

// 6.1.1 首页入口按钮组：页面安全边距常量（禁止在页面里写 16/12 字面量）
var padX = 16;
var padY = 12;
var marqueeH = 36;            // 底部公告横幅高（6.1.1 基准 36）
var topBarButtonGap = 8;      // 右上 6 枚圆形按钮的水平间距

function clamp(v, lo, hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// 4.5 缩放因子：只用于字号 / 描边 / 圆角 / 图标（SgsTheme.dp）
function scaleFactor(w, h) {
    return clamp(Math.min(w / BASE_W, h / BASE_H), 0.80, 1.60);
}

// 4.5 页面安全边距
function margin(w) {
    return clamp(Math.round(0.06 * w), 48, 120);
}

// 4.5 居中面板（选择 / 登录 / 注册）：panelW 与 panelH ≤ 0.72·H
function panelW(w) {
    return clamp(Math.round(0.32 * w), 380, 520);
}
function panelH(w, h) {
    return Math.min(clamp(Math.round(0.62 * h), 360, 640), Math.round(0.72 * h));
}

// 4.5 / 6.1.1 模式卡：横排，间距 clamp(round(0.018·W),16,32)
// ★W<1100 时 cardW 取下限 170、gap 不小于 16；W>1800 时 cardW 取上限 230，
//   多出的宽度进 letterbox（4.5.5），不拉宽卡片 —— 以上均由下面的 clamp 保证。
function modeCardW(w) {
    return clamp(Math.round(0.155 * w), 170, 230);
}
// 6.1.1：cardH = 1.35·cardW，由 cardW 推导（不再依赖 H）；调用点一律传 root.width。
function modeCardH(w) {
    return Math.round(1.35 * modeCardW(w));
}
function modeCardGap(w) {
    return clamp(Math.round(0.018 * w), 16, 32);
}

// ★信息架构修订（2026-11-12）首页右侧大按钮（大类入口，竖排）：
//   大按钮宽 clamp(round(0.17·W),180,260)、高 clamp(round(0.09·H),64,92)、
//   纵向间距 clamp(round(0.02·H),16,28)；右缘 padX、整组垂直居中。
function catBtnW(w) {
    return clamp(Math.round(0.17 * w), 180, 260);
}
function catBtnH(h) {
    return clamp(Math.round(0.09 * h), 64, 92);
}
function catBtnGap(h) {
    return clamp(Math.round(0.02 * h), 16, 28);
}

// 4.5 房间列表浮层（模式大厅）
function lobbyW(w) {
    return clamp(Math.round(0.62 * w), 640, 1040);
}
function lobbyH(h) {
    return clamp(Math.round(0.72 * h), 420, 700);
}

// 4.5 断点：W < 1100 降一级、H < 700 面板最大高 0.82·H
function isNarrow(w) {
    return w < 1100;
}
function isShort(h) {
    return h < 700;
}

// 模态对话框宽度（4.5「内容超高则内部滚动」：宽度只随视口小幅变化）
function dialogW(w) {
    return clamp(Math.round(0.42 * w), 360, 560);
}

// ---------------- 4.5.4 RoomPage ----------------
// ★2026-11-15：infoH() 已删除 —— 房间等待页的独立信息行（RoomInfoBar）整体撤掉，
//   房名/房号/模式·人数/房主/状态并入 `RoomTitleBar`（高度走 titleBarH）。
//   保留这个空壳函数只会让「条高走公式」类判据对着死代码变绿，故一并移除。
function actionBarH(h) {
    return clamp(Math.round(0.075 * h), 48, 72);
}
function sideW(w) {
    return clamp(Math.round(0.24 * w), 240, 340);
}
function seatGap(w) {
    return clamp(Math.round(0.012 * w), 10, 18);
}
// 4.5.4 座位网格：cols = 2(≤4) / 3(5–6) / 4(7–8)
function seatCols(n) {
    return n <= 4 ? 2 : (n <= 6 ? 3 : 4);
}
function seatRows(n) {
    return Math.ceil(n / seatCols(n));
}
// ---------------- 6.3.2 防占座倒计时 ----------------
// PendingReadyBanner：高 clamp(0.05·seatAreaH, 28, 40)，与金色全员就绪横幅互斥。
function pendingBannerH(seatAreaH) {
    return clamp(Math.round(0.05 * seatAreaH), 28, 40);
}
// PrepareDeadlineBar：高 clamp(0.02·cardH, 3, 5)dp（调用点再套 SgsTheme.dp）。
// 只给"条"用；同区域内「N s」文字与秒数不占这个高度。
function deadlineBarH(cardH) {
    return clamp(Math.round(0.02 * cardH), 3, 5);
}

// 4.5.4 右栏三段：cfgH / packH / chatH（chatH ≥ 180，不足时先压缩 cfgH，再压 packH）
function cfgH(seatAreaH) {
    return clamp(Math.round(0.30 * seatAreaH), 120, 200);
}
function packH(seatAreaH) {
    return clamp(Math.round(0.14 * seatAreaH), 56, 96);
}
function rightColHeights(seatAreaH, gap) {
    var cfg = cfgH(seatAreaH), pack = packH(seatAreaH);
    var chat = seatAreaH - cfg - pack - 2 * gap;
    if (chat < 180) {
        var take = Math.min(180 - chat, cfg - 120);      // 先压 cfgH，下限 120
        cfg -= Math.max(0, take);
        chat = seatAreaH - cfg - pack - 2 * gap;
        if (chat < 180) {
            var take2 = Math.min(180 - chat, pack - 56); // 再压 packH，下限 56
            pack -= Math.max(0, take2);
            chat = seatAreaH - cfg - pack - 2 * gap;
        }
    }
    return { cfg: cfg, pack: pack, chat: chat };
}

// ---------------- 4.5.5 GamePage 四区 ----------------
function menuH(h) {
    return clamp(Math.round(0.055 * h), 32, 56);
}
function userH(h) {
    return clamp(Math.round(0.30 * h), 190, 300);
}
function chatW(w) {
    return clamp(Math.round(0.20 * w), 220, 300);
}
function centerW(w) {
    return w - chatW(w);
}
function centerH(w, h) {
    return h - menuH(h) - userH(h);
}

// 4.5.5 UserArea（★#193 2026-11-16 用户区按官方布局重排）：
//   行1 toolRow（sgs.actionCol）：托管（小）+ 阶段提示（条件）+ 状态小字
//       —— 装备栏/手牌区上方，托管靠左（装备栏上方）、阶段提示在其右（装备栏与
//       手牌区交界上方）；行2：装备栏 | 手牌区（手牌数在右）| MyHeroFrame（最右）。
function userPad() {
    return 12;
}
function userGap() {
    return 10;
}
function userInnerH(h) {
    return userH(h) - 2 * userPad();
}
function toolRowH(h) {
    return clamp(Math.round(0.075 * userH(h)), 22, 28);
}
function equipRailW(w) {
    return clamp(Math.round(0.16 * w), 170, 230);
}
function myHeroW(w, h, ratioHero) {
    return Math.round(userInnerH(h) * ratioHero);
}
function handAreaW(w, h, ratioHero) {
    // ★#193：原 actionCol 独立列取消（托管/阶段提示升为顶行 toolRow），
    //   MyHeroFrame 移最右；手牌区吃掉原 actionCol 宽度。
    return w - 2 * userPad() - equipRailW(w) - myHeroW(w, h, ratioHero)
             - 2 * userGap();
}
// 4.5.5 PromptStrip
function promptH(h) {
    return clamp(Math.round(0.32 * userH(h)), 70, 96);
}
function playH(w, h) {
    return userInnerH(h) - promptH(h) - userGap();
}

// 4.5 宽高比保护：W/H > 2.0 中央区左右留 letterbox
function letterbox(w, h) {
    return (w / h) > 2.0 ? Math.round((w - 2.0 * h) / 2) : 0;
}

// ---------------- 8.1.1 / 8.1.2 / 8.1.3 官方十周年分区座位环（第 8 章） ----------------
// ★本段是 8.1.3「座位尺寸求解算法」的唯一实现：seatW 是**运行时算出来的**，
//   不是常量表；3–8 人共用同一算法，不写死任何人数坐标；只依赖视口与人数，
//   不依赖任何游戏规则（1.3 约束①）。V8-23 用 8.1.4 基准表逐项断言（±1dp）。
// ★第 4 章的三个 Row/Column 骨架已由 SeatRing/SeatUnit 取代，ringSideCount /
//   ringTopCount 保留供房间页等非对局页复用，对局页不再使用。
var SEAT_W_MAX = 156;
var SEAT_W_MIN = 64;

function ringSideCount(n) {
    return Math.min(2, Math.floor(n / 3));
}
function ringTopCount(n) {
    return Math.max(0, n - 2 * ringSideCount(n));
}
// 旧骨架的座位宽高（RoomPage 等非对局页仍用；GamePage 已改用 solveSeatLayout）
function gameSeatW(cw) {
    return clamp(Math.round(0.115 * cw), 84, 140);
}
function gameSeatH(ch) {
    return clamp(Math.round(0.135 * ch), 96, 170);
}

// 8.1.1：stageW = clamp(round(0.36·centerW),280,420)，stageH = clamp(round(0.24·centerH),110,170)
function stageW(cw) {
    return clamp(Math.round(0.36 * cw), 280, 420);
}
function stageH(ch) {
    return clamp(Math.round(0.24 * ch), 110, 170);
}
// ★8.1.1 牌局信息条高度：与 8.1.2 的顶排 `topY` 联动，防止两层常驻条互相压叠。
//   基准 1280×800 → 28dp（8.1.1 表格的定值）。
function gameInfoH(h) {
    return clamp(Math.round(0.035 * h), 22, 28);
}
// ★8.1.2 顶排间距（唯一实现）：官方「顶排间距 = 剩余宽度 7%」，超过 5 席时按
//   max(gap, gapTop·5/nTop) 收紧（8.1.2 回退段的同一公式）。
function gapTopOf(cw, nTop) {
    var g = 0.07 * cw;
    if (nTop > 5) g = Math.max(12, g * 5 / nTop);
    return g;
}
// ★顶部常驻条（8.1.1 牌局信息条 / PlayTimerBar）的水平让位：
//   8.1.1 的信息条是 `(padX, padY, centerW-2·padX, 28)`=本地 12–40 的**全宽**条，
//   而 8.1.2/8.1.4 的顶排 `topY = padY + 0.025·centerH` = 25，两者在 25–40 必然相交
//   （实测截图：顶排座位卡整齐切断信息条金色下边框）。8.1.3 红线要求 8.1.4 坐标表
//   零改动、seatW 3–8 人恒为 127，故**只能让顶部条水平让位**：右缘收在最左那张
//   顶排座位卡的左边再退 gap，绝不压缩武将牌尺寸。
//   基准 1024：3/5/7 人 321、4 人 420、6/8 人 222（≥ 三项文字约 190dp）。
function topRowLeft(cw, nTop, seatW) {
    if (nTop <= 0) return cw;
    var rowW = nTop * seatW + Math.max(0, nTop - 1) * gapTopOf(cw, nTop);
    return (cw - rowW) / 2;
}
function infoBarW(cw, nTop, seatW, padX, gap) {
    var avail = topRowLeft(cw, nTop, seatW) - padX - gap;
    return clamp(Math.round(Math.min(cw - 2 * padX, avail)), 160, cw - 2 * padX);
}
// 中心 (0.50, 0.52)（8.1.5）：基准 1024×516 → 369×124 @ (327.5, 206.3)
function stageRect(cw, ch, shrink) {
    var k = shrink ? 0.85 : 1.0;
    var w = stageW(cw) * k, h = stageH(ch) * k;
    return { x: (cw - w) * 0.50, y: ch * 0.52 - h * 0.50, w: w, h: h };
}

// 8.1.2 人数 → 分区表（n = N-1，恒满足 nTop + 2·nSide = n）
function seatPartition(n, N) {
    var t = { 1: 1, 2: 2, 3: 1, 4: 2, 5: 3, 6: 2, 7: 3 };
    var s = { 1: 0, 2: 0, 3: 1, 4: 1, 5: 1, 6: 2, 7: 2 };
    if (t[n] !== undefined && (nTopOk(t[n], s[n], n)))
        return { nTop: t[n], nSide: s[n] };
    // 回退（N=2 或 N>8 / 1v1 / 欢乐成双）
    var side = clamp(Math.round((N - 1) / 4), 0, 2);
    return { nTop: Math.max(0, n - 2 * side), nSide: side };
}
function nTopOk(t, s, n) {
    return (t + 2 * s) === n;
}

// 8.1.2 统一坐标公式：输出 slot[k-1]（k=1…n，右列自下而上 → 顶排自右向左 → 左列自上而下）
function seatRects(cw, ch, n, part, seatW, unitH, padX, padY) {
    var nTop = part.nTop, nSide = part.nSide;
    var gapTop = gapTopOf(cw, nTop);
    var topY = padY + 0.025 * ch;
    var sideIn = 0.016 * cw;
    var gapSide = 0.16 * (ch - unitH);
    var xL = padX + sideIn;
    var xR = cw - padX - sideIn - seatW;
    var rowW = nTop * seatW + Math.max(0, nTop - 1) * gapTop;
    var x0 = (cw - rowW) / 2;

    var top = [];
    for (var i = 0; i < nTop; ++i)
        top.push({ x: x0 + i * (seatW + gapTop), y: topY, w: seatW, h: unitH });

    var ys = [];
    if (nSide === 1) {
        ys.push((ch - unitH) / 2);
    } else if (nSide >= 2) {
        var y0 = (ch - (2 * unitH + gapSide)) / 2;
        ys.push(y0, y0 + unitH + gapSide);
    }
    var right = [], left = [];
    for (var j = 0; j < ys.length; ++j) {
        right.push({ x: xR, y: ys[j], w: seatW, h: unitH });
        left.push({ x: xL, y: ys[j], w: seatW, h: unitH });
    }
    var slot = right.slice().reverse().concat(top.slice().reverse(), left);
    return slot.slice(0, n);
}

function rectsOverlap(a, b) {
    return a.x < b.x + b.w && a.x + a.w > b.x && a.y < b.y + b.h && a.y + a.h > b.y;
}
function seatGapsOk(rects, gap) {
    for (var i = 0; i < rects.length; ++i) {
        for (var j = i + 1; j < rects.length; ++j) {
            var a = rects[i], b = rects[j];
            if (rectsOverlap(a, b)) return false;
            var xOverlap = a.x < b.x + b.w && a.x + a.w > b.x;
            var yOverlap = a.y < b.y + b.h && a.y + a.h > b.y;
            if (yOverlap) {
                var gx = (a.x >= b.x + b.w) ? (a.x - b.x - b.w) : (b.x - a.x - a.w);
                if (gx < gap) return false;
            } else if (xOverlap) {
                var gy = (a.y >= b.y + b.h) ? (a.y - b.y - b.h) : (b.y - a.y - a.h);
                if (gy < gap) return false;
            }
        }
    }
    return true;
}
function seatBoundsOk(rects, cw, ch, padX, padY) {
    for (var i = 0; i < rects.length; ++i) {
        var r = rects[i];
        if (r.x < padX || r.y < padY || r.x + r.w > cw - padX || r.y + r.h > ch - padY)
            return false;
    }
    return true;
}

// 8.1.3 从 seatW_max 向下逐 dp 找首个可行解；三级降级链严格按方案书 8.1.3：
//   ① stage 缩小一级（0.85×）重试；
//   ② 仍不可行 → 隐藏非关键叠层（距离胶囊、装备文字缩写）并把间距预算减半重试；
//   ③ 仍不可行 → 按 seatW_min 强制布局（不重叠优先）+ 页面显「分辨率过低」。
// 返回 { seatW, unitH, rects, stage, degraded, hideOptional, forced, nTop, nSide }
function solveSeatLayout(cw, ch, N, ratioHero, padX, padY, gap) {
    var n = Math.max(1, N - 1);
    var part = seatPartition(n, N);
    var attempts = [
        { shrink: false, hideOptional: false, gapK: 1.0 },
        { shrink: true,  hideOptional: false, gapK: 1.0 },
        { shrink: true,  hideOptional: true,  gapK: 0.5 }
    ];
    for (var ai = 0; ai < attempts.length; ++ai) {
        var a = attempts[ai];
        var st = stageRect(cw, ch, a.shrink);
        var effGap = gap * a.gapK;
        var forbidden = { x: st.x - effGap, y: st.y - effGap,
                          w: st.w + 2 * effGap, h: st.h + 2 * effGap };
        for (var w = SEAT_W_MAX; w >= SEAT_W_MIN; --w) {
            var h = w / ratioHero;
            var rects = seatRects(cw, ch, n, part, w, h, padX, padY);
            if (!seatBoundsOk(rects, cw, ch, padX, padY)) continue;
            var hitStage = false;
            for (var i = 0; i < rects.length; ++i)
                if (rectsOverlap(rects[i], forbidden)) { hitStage = true; break; }
            if (hitStage) continue;
            if (!seatGapsOk(rects, effGap)) continue;
            return { seatW: w, unitH: h, rects: rects, stage: st,
                     degraded: a.shrink || a.hideOptional,
                     hideOptional: a.hideOptional,
                     nTop: part.nTop, nSide: part.nSide, forced: false };
        }
    }
    // ③ 强制按 seatW_min 布局（不重叠优先）
    var st3 = stageRect(cw, ch, true);
    var h3 = SEAT_W_MIN / ratioHero;
    return { seatW: SEAT_W_MIN, unitH: h3,
             rects: seatRects(cw, ch, n, part, SEAT_W_MIN, h3, padX, padY),
             stage: st3, degraded: true, hideOptional: true,
             nTop: part.nTop, nSide: part.nSide, forced: true };
}
// 六段阶段进度条 / 牌局信息条（中央区顶部与底部）
function phaseStripH(h) {
    return clamp(Math.round(0.045 * h), 18, 30);
}
// ChatArea 三段的固定高：身份构成条 + 出牌记录框（聊天框吃剩余）
function roleBarH(h) {
    return clamp(Math.round(0.05 * h), 22, 34);
}
function battleLogH(h) {
    return clamp(Math.round(0.34 * h), 120, 260);
}
// 手牌卡高（8.5.1）：cardH = clamp(round(0.78·playH), 88, 190)，
//   ★且不得超过 playH − topReserve(12dp)：选中上浮 12dp 需要顶部预留。
//   原实现取 0.72·userH 再 min(playH) → playH=129 时卡高正好 129，
//   加 12dp 预留后卡下沿超出 Flickable 12dp 被 clip 裁掉（8.5.1「选中不被裁切」失效）。
function handCardH(playH, userH) {
    var h = clamp(Math.round(0.78 * playH), 88, 190);
    var cap = Math.max(60, playH - 12);
    return Math.min(h, cap);
}

// ---------------- 7.1.3 / 7.2 MatchPage（两态共用同一套几何） ----------------
function matchPanelW(w) {
    return clamp(Math.round(0.44 * w), 420, 640);
}
function matchPanelH(h) {
    return clamp(Math.round(0.42 * h), 300, 420);
}
function chipW(w) {
    return clamp(Math.round(0.09 * w), 84, 128);
}
function chipGap(w) {
    return clamp(Math.round(0.012 * w), 10, 18);
}
// 7.1.3 座位胶囊**实际**宽度：chipW 只是上限，n 枚胶囊 + (n-1) 个间隔 + 左右内边距
// 必须塞进牌匾宽度之内，否则首尾两枚会被牌匾裁掉（首版 5 人局实测：115×5+15×4=635 > 563）。
function matchChipWidth(cap, panelW, n, gap, pad) {
    if (n <= 0) return 0;
    var avail = (panelW - 2 * pad - (n - 1) * gap) / n;
    return Math.max(40, Math.min(cap, Math.floor(avail)));
}

// ---------------- 6.1.1 首页入口按钮组（首页 / 顶栏 / 公告横幅） ----------------
// 模式卡组顶边 y（整组水平居中，不再 anchors.centerIn 垂直居中）
function modeCardsY(h) {
    return clamp(Math.round(0.30 * h), 180, 280);
}
// 右上 6 枚圆形 GiltIconButton 边长
function topBarButtonSize(w) {
    return clamp(Math.round(0.032 * w), 34, 44);
}
// 左上个人中心卡
function profileCardW(w) {
    return clamp(Math.round(0.22 * w), 240, 320);
}
function profileCardH(h) {
    return clamp(Math.round(0.11 * h), 72, 100);
}
// 底部公告横幅宽（右侧预留 96 给竖排 SealTag）
function marqueeW(w) {
    return w - 2 * padX - 96;
}

// ---------------- 2026-11-13 信息架构二次修订（用户定稿） ----------------
// 首页右侧竖排「玉牌」功能按钮；大类入口移到画面中央，不再与功能列共用一列。
function sideActionW(w) {
    return clamp(Math.round(0.13 * w), 132, 190);
}
function sideActionH(h) {
    return clamp(Math.round(0.072 * h), 48, 66);
}
function sideActionGap(h) {
    return clamp(Math.round(0.012 * h), 8, 14);
}
// 大厅窄标题栏（滚动横幅 + 设置 / 返回首页），刻意比 TopBar 矮很多。
// ★2026-11-13 第二轮：用户要求「还可以再矮一点」，0.05H→0.042H，上下限 26–34。
function titleBarH(h) {
    return clamp(Math.round(0.042 * h), 26, 34);
}
// 大厅 tab 控件头部行高（tab 标题与右侧公共筛选控件同一行）。
function tabHeadH(h) {
    return clamp(Math.round(0.055 * h), 34, 46);
}
// 世界聊天自下向上弹出的小面板（刻意不大，不压房间列表）。
function chatPopupW(w) {
    return clamp(Math.round(0.30 * w), 300, 420);
}
function chatPopupH(h) {
    return clamp(Math.round(0.32 * h), 200, 280);
}
// 首页左上玩家资料卡（重做后的圆形头像徽章直径基准）。
function profileBadgeH(h) {
    return clamp(Math.round(0.10 * h), 64, 92);
}
// 辅助子页（设置 / 排行 / 资料 / 公告）的紧凑页头高：牌匾小一号，右侧「返回」。
function subPageHeaderH(h) {
    return clamp(Math.round(0.075 * h), 44, 58);
}
// 左侧竖排分栏 tab 的列宽（设置页 / 个人中心共用）。
function tabRailW(w) {
    return clamp(Math.round(0.14 * w), 150, 200);
}
// 左侧 tab 与右侧内容区之间的间距。
function tabRailGap(w) {
    return clamp(Math.round(0.012 * w), 10, 18);
}
// 排行榜「附近名次」浮层宽度上限（原先的「我的名次」固定条已按用户评审删除，
// 2026-11-13 第二轮：我的名次改为表头右上角一行小字，不再占一条横条）。
function rankNearPanelW(w) {
    return clamp(Math.round(0.46 * w), 260, 420);
}

