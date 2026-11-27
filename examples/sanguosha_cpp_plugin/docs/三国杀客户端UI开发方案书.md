# 三国杀客户端 UI（Qt Quick）开发方案书

| 项目 | 内容 |
|---|---|
| 版本 | **v3.34**（★匹配过程可见化：`MatchPage` 按 300ms/位逐个点亮 AI 并显示 `(N/总数)` 进度，匹配页在路由中压过 `inGame`，最短展示 = `aiCount×300ms + anim.turn`；★选将对话框**不再压暗桌面**，直接浮在真实对局页面上；★AI 思考节拍改为 1–3s 随机、选将 2–3s 随机，保证「等待主公选将」阶段可见） |
| 日期 | 2026-11-25 |
| **行业标准基准** | ★**游卡《三国杀 Online》十周年版本（含 OL 互通版）为唯一界面行业标准**：登录链、首页/模式大厅、3–8 人武将布局、配色、控件样式、配音插入点一律以该版本为准。仅 4.5 开头「有意偏离清单」列出的条目按本工程业务实际处理，其余不得自行发挥 |
| 上游依据 | `三国杀卡牌游戏总体开发方案书.md`（**v6.12**）**2.6.0 / 2.6.1 / 2.6.4 / 2.6.5 / 12.7**（源码目录、构建、安装、运行时布局的唯一权威）、2.5 / 2.6.3、第 7.5 节、第 8.10 节、第 12 章（S9）、第 13 章（S10）；游卡《三国杀 Online》十周年版本官方界面（见 3.8.1 / 4.5 / 8.1.2 / 3.9.6） |
| 项目进度口径 | **第 2 章（契约补齐与 GUI 数据通道）已收口**：G-01…G-19 与 C-01…C-06（含 C-06 / D-01 的 `AskStatePush` 脱敏广播、协议 MINOR `1.2`、客户端 `askState` 与 Mock 同步）全部落地，L1 静态验收脚本全绿。**第 3 章（设计系统与自绘资源体系）已交付**：`SgsTheme` + 主题包三 provider（art / audio / theme）+ 自绘控件集 + `FontFx` + 展厅载体全部落地；L1 静态 **88 项**、L2 运行期 **45 项**、第 2 章回归 **35 项**全绿，Release + Mock 双构建零警告（2026-11-15 复审终态）。**第 4–8 章已交付并收尾**：`qml/main.qml` 为 `Route.resolve()` 路由壳，驱动 15 个业务页面（含对局界面、大厅 / 排行 / 聊天、服务器配置四级读取）；第 8 章 7 项实局手动项属发布门禁遗留。**第 9–13 章已交付**：Ask 交互体系、动画场景层、结算与缩放、录像系统、客户端侧扩展落地手册均已落地；第 13 章自动/手动验收见 `examples/sanguosha_client/docs/S10_ch13_测试与验收.md`。**第 14 章验收体系已落地**：L1/L2/真机脚本、14.6 清单、14.7 待办登记、14.8 落位表、14.9 收口与 14.10 章节确认记录均已落盘，测试与验收见 `examples/sanguosha_client/docs/S10_ch14_测试与验收.md` |
| 源码基线 | GalaxyFramework `dev` 分支 `a4c09e532b6f18dea6f85c17f27a05ae746644fe`（2026-10-31）；服务端插件 `examples/sanguosha_cpp_plugin/`；客户端 `examples/sanguosha_client/`（S9 完成态；**G-01…G-19 契约与 GUI 数据通道已落地**：`apps/sgs_qt/main.cpp`、`qml/main.qml`、`qml/js/i18n.js`、`modules/game` 表现侧字段与只读查询；**C-01…C-06 已于第 2 章落地**，见 2.7；**第 3 章设计系统已落地**：`apps/sgs_qt/{theme,art,audio}/`、`qml/theme/`、`qml/controls/`、`qml/components/`、`qml/fx/`、`qml/gallery/`，见第 3 章） |
| 客户端技术基线 | **Qt 5.15.x LTS**（本机实测 **5.15.19**；版本窗口硬校验，禁止 Qt6）、C++17、CMake ≥ 3.16、`QGuiApplication` + QML |
| 适用范围 | `examples/sanguosha_client/apps/sgs_qt/` 界面本体，以及为支撑界面所必需的**契约补齐**（`modules/game` 的表现侧字段、资源与数据通道） |
| 不适用范围 | 游戏逻辑（属 `modules/game` + `sgs_core`）、通信（属 `libs/galaxy_client_sdk`）、服务端（`examples/sanguosha_cpp_plugin`） |
| 与总体方案书的关系 | 总体方案书 13 章扩展影响矩阵已注明"Qt Quick UI（GUI 模式）：技术路线已在第 12 章明确，**不再另出总体方案书**"。本文是第 12 章的**实施级展开**，只写"界面怎么做、按什么顺序做、怎么验收"，不重述第 12 章已定的架构结论；★**客户端源码目录、构建目录、安装目录、安装内运行时布局一律以总体方案书 2.6.4 / 2.6.1 / 2.6.5 为唯一权威，本文 1.4 只做 UI 侧内部细化并引用**，凡与总体方案书冲突，以总体方案书为准 |

**阅读约定**：本文所有"源码依据"均指当前基线（dev `a4c09e5`）下的真实文件与符号；文中 `★` 标记表示红线或易错点。

**★版本规则（强制）**：

1. 本文**只保留当前技术路线**，**不保留任何修订历史、变更记录、"第 N 轮审查"之类的过程痕迹**——需要追溯时用版本库，不写在文档里。
2. 任何内容变更（新增章节、修正结论、调整方案、补充功能项）都必须**同步递增版本号**，版本号即当前内容的唯一标识：
   - **补丁级**（v1.x → v1.x+1）：补充细节、新增验收项、修正局部结论；
   - **次版本**（v1.x → v2.0）：技术路线、目录结构、契约口径发生变更。
3. 版本号变更后，本文全部内容即为"当前方案"，不得出现"原方案如何、现改为如何"的对照写法。

---

## 1. 总述

### 1.1 定位

S9 阶段已交付：通信 SDK（`libs/galaxy_client_sdk`）、无头客户端（`apps/sgs_headless`）、录像（`modules/replay`）、`AutoPlayDriver` / `RoomFlowDriver`、`MockGameClient` 桩，以及 `apps/sgs_qt` 的骨架（`main.cpp` 暴露 `GameClient` + `qml/main.qml` 占位）。**M5 里程碑达成即意味着"客户端 C++ 业务层（协议 / 状态镜像 / Ask 引导 / 服务端链路）已具备"**，但明确不覆盖 UI 交互、美术资源与操作手感。

因此 S10 的 UI 任务不是"开发游戏逻辑"，而是：

1. **绑定**：把 QML 界面接到 `GameClient` 已冻结的契约上（总体方案书 12.8 阶段 B：QML 零改动、替换桩即可运行）；
2. **补齐**：把"界面必需但契约里还没有"的表现侧字段补进 `modules/game`（只新增、不删改，遵循 SemVer）；
3. **建体系**：建立主题 / 自绘控件 / 资源目录 / Ask 面板工厂 / 事件表现映射五套体系，使后续"加武将、加卡牌、加玩法模式、无头能力扩展"时界面能同步适配。

### 1.2 功能清单（本文要开发的全部功能）

功能编号 `F-xx`，后续各章按此编号追踪交付与验收。

| 编号 | 域 | 功能 | UI 承载 | 依赖契约（源码依据） | 备注 |
|---|---|---|---|---|---|
| F-01 | 连接 | **服务器选择页**：多服务器条目（显示名 / 地址 / 端口 / WS / 传输方式）持久化、选中即建连 | `ServerSelectPage` | `GameClient::connectToServer()`（`modules/game/include/game_client.h`） | 异步：必须等 `connectedChanged(true)` 再 login（12.4.1 第 4 条） |
| F-02 | 连接 | 登录 / **独立注册页**（基于当前服务器创建账号）/ 注册后登录 | `LoginPage` / `RegisterPage` | `login()` / `loginOrRegister()` / `registerAccount()` | `--auto-register` 语义对应 `loginOrRegister` |
| F-03 | 连接 | 连接状态、错误 toast（含错误码） | `Toast` | `connected` / `loggedIn` / `errorOccurred(code,msg)` | 业务错误码 10001–10030 见总体方案书 2.4.2 |
| F-04 | 连接 | 版本过低提示并阻断重连 | `UpgradeDialog` | `versionMismatch(coreVer,protoVer,clientVerMin)` | 三版本分层校验（12.6 第 4 条） |
| F-05 | 账号 | 昵称创建 / **玩家资料页修改昵称** / 查询本人与目标资料 | `ProfilePage` / `NicknameDialog` | `createNickname()` / `changeNickname()` / `queryProfile()` | 失败码：10003 违规 / 10004 占用 / 10005 冷却 / 10006 已有 / 10007 尚无 |
| F-06 | 账号 | 退出登录、改密（改密走框架 0x0016，成功后强制重登） | `SettingsPage`「账号安全」tab | `logout()`；改密属框架消息，UI 侧仅做"改密即掉线"提示 | 对局中禁止改密降级为 UI 约束（2.2）；★改密**不在玩家资料里**（2026-11-13 评审结论） |
| F-07 | 大厅 | 玩法模式列表（名称 / 人数区间 / 默认配置） | `ModeSelectPage` 大类大按钮 → `ModeLobbyPage` 三页签 | `0x1040 GetModeInfo` → `modeInfoReceived(modes)` | ★服务端已实现；`getModeInfo()` 已补 `Q_INVOKABLE`（G-08，2.7 A 表）；★2026-11-12 信息架构修订：首页不再摆模式卡，按 `category` 归并成大类大按钮（当前「身份局」），点入大厅后由顶部页签切场次 |
| F-08 | 大厅 | 房间列表（刷新 / 过滤 / 排序 / 人数 / 状态 / 加密 / 锁定 / label） | `RoomListPanel` | `refreshRoomList()` + `roomList` 模型（字段见 `libs/.../service/service_util.h::room_entry`） | 字段：`room_id/category/current_players/max_players/state/encrypted/locked/label`；`encrypted` 显锁徽 + 加入时弹密码框，`state=1` 或 `locked=true` 显「游戏中 / 已锁定」且加入禁用（4.5.3 B / 6.1） |
| F-09 | 大厅 | 建房（房间名 / 人数 / 出牌时长 / 允许聊天 / 允许旁观 / **加密开关 + 密码**） | `CreateRoomDialog` | `createRoom(cfg)` + 建房成功后 `updateRoomConfig(patch)`（6.2） | ★**仅这 6 类暴露给用户**；点将 / 禁将 / 武将包 / 卡牌包 / 等级 / 积分 / 防作弊一律由服务端管理员配置设定，**普通场永久不提供用户入口**（6.1.0 / 6.2） |
| F-10 | 大厅 | 按 roomId 精确查询、快速加入 | `RoomListPanel` | `queryRoom(id)` / `quickJoin(category)` | 精确查询结果经 `roomQueried`；★快速加入必须传 `category="sanguosha_identity"`（框架按 category 精确匹配非满 / 非加密 / 未锁 / PREPARING 房），**禁止传 label 或空串**（C-08）；**无可加入房间返回 `RoomNotFound(2001)`，不自动建房**（6.1） |
| F-11 | 大厅 | 加入 / 离开房间（**加密房密码弹窗**） | `RoomPage` / `PasswordDialog` | `joinRoom(id,pwd)` / `leaveRoom()` | 对局中 `leaveRoom` 判逃跑（8.10），UI 必须二次确认；`WrongPassword` / `PasswordTooLong` / `RoomLocked` 三类回执给中文提示 |
| F-12 | 大厅 | 公告列表与"公告已更新"提示 | `AnnouncePage` | `refreshAnnouncements()`（0x1020）+ `announcementChanged`（0x1022） | 内容 ≤4096 字符 |
| F-13 | 大厅 | 排行榜（Top100 + 自己 + 自己 ±5） | `RankPage` | `refreshLeaderboard(offset,count,name)`（0x1060）+ `leaderboardRefreshed`（0x1062） | 框架为 ordinal ranking，**禁止渲染并列同名次**（`sgs_leaderboard.proto` 注释） |
| F-14 | 房间 | 座位表（编号 / 头像 / 昵称 / 准备态 / 房主 / AI / 在线 / 同 IP / 踢人 / 未准备倒计时） | `SeatTablePanel` | `players`（`PlayerListModel`） + `queryProfile()` → `profileReceived` + `RoomTimerPush`（S-14 / D-02） | role 见 `player_list_model.h::Roles`；★同 IP 逐座位角标依赖 **C-09**；未准备倒计时由 **S-14 广播驱动**（主框架 `broadcastRoom` 已支持）、**C-12** 解码，补丁合流前仅临时参考态（6.3.2） |
| F-15 | 房间 | 准备 / 取消准备、全员就绪提示 | `RoomPage` | `setReady(bool)` + `allReady` | 框架 endGame 后自动重置就绪态，直接 `setReady(true)` 即可 |
| F-16 | 房间 | 房主改配置（出牌时长 / 聊天 / 允许旁观） | `RoomConfigDialog` | `updateRoomConfig(patch)`（0x1046） | ★`seat_count` 是系统锁定项（改回 `10001`，UI 只读 + 锁图标）；`allow_spectate` 为 `user_editable:true` **可改且回执生效**，但旁观功能本身待 S-11；越界回 `10002`（附 min/max） |
| F-17 | 房间 | 踢人 | `SeatTablePanel` | `kickPlayer(seat)`（0x104E） | 禁踢自己 → `CannotKickSelf(2016)` |
| F-18 | 房间 | 开局 | `RoomPage` | `startGame()`（0x1044） | 不满员 → `2015 RoomNotFull`；终检失败 → `10020` |
| F-19 | 房间 | 房主转移 / 房间解散 / 房间事件提示（含防占座单步直出） | `Toast` + `RoomPage` | `ownerChanged(seat,isSelf)` / `roomDismissed()` / `roomEvent(evt)` | evt 码全集 `PlayerJoin=1…RoomDismiss=10`、`RoomTimer=11`；`AskLeave=8` / `KickSuggest=9` 走 6.3 单步直出 |
| F-20 | 人机 | 创建 PVE 会话（人数 / 出牌时长 / **武将包 / 卡牌包 / 点将 / 禁将**）+ **匹配 AI 过程画面** | 大厅「人机对战」页签「开始对战」→ `MatchPage`；「对战设置」→ `PveSetupDialog`（7.1.1，设置 + 开始按钮形态）；点将/禁将 → **`HeroPicker` 武将选择弹窗**（7.1.2.1，按包分组、左竖排 tab、包级全选/反选） | `createPveSessionWithConfig()`（0x1050，**S-16 / C-13** 扩字段） | ★单机可设包与点将禁将；**无等待页 / 无房间概念 / AI 自动入局**；积分任何场次不暴露（6.1.0 / 7.1） |
| F-21 | 人机 | 离开 PVE 会话 | `GamePage` | `leavePveSession()`（0x1052） | 同上 |
| F-22 | 人机 | PVE 会话事件与"再来一局" | `ResultPage` | `pveSessionStarted()` / `pveSessionEnded()`（0x104C：SessionStart=1/SessionEnd=2/Dismiss=3） | PVE 无框架房间，`roomDismissed()` 永不触发（7.3.2）；★#191（2026-11-16）：`PveLeaveRsp` 成功与 `Dismiss` 推送必须**全清房间残留态**（`resetRoomState()`，含 `inRoom_`），`pveSessionEnded()` **单发去重**（同一次结束的两条通知只 emit 一次） |
| F-23 | 竞技 | 竞技场「敬请期待」占位画面（漂亮牌匾 + 中文说明） | `ModeLobbyPage` 大厅「竞技场」页签内嵌 `ArenaSoonPanel`（与 `MatchPage` `comingSoon` 态同源组件） | 不调用 `startMatch()`（0x1082） | 计划性延后（S10）；本期**不实现**入队 / 排队计时 / 匹配成功；既有客户端消息常量与属性保留不动（7.2）；★2026-11-12 起占位入口收进大厅页签，不再是首页独立卡 |
| F-24 | 对局 | 座位布局（按 `seat_count` 自适应 3–8 人） | `GamePage` + `SeatRing` | `players` / `mySeat` / `turnSeat` | 禁止写死 8 人布局（见第 13 章） |
| F-25 | 对局 | 武将框（**大图** + 无图占位）、势力、血量、护甲（预留） | `SeatView` | `heroId` / `heroName` / `kingdomName` / `hp` / `maxHp` / `armor` | 护甲 S10 恒 0，仅预留渲染位 |
| F-26 | 对局 | 身份标记（本人恒显；他人阵亡或 `roleRevealed` 后显） | `RoleBadge`（自绘） | `role` / `roleName` / `roleRevealed` | 主公 = 0，未亮 = 255 |
| F-27 | 对局 | 装备区（武器 / 防具 / −1 马 / +1 马 / 宝物，5 槽） | `EquipArea`（自绘） | `equips` → 结构化 `equipSlots` | ★当前 `equips` 扁平化丢失槽位（见 G-07） |
| F-28 | 对局 | 判定区（乐不思蜀 / 闪电 / 兵粮寸断，**自绘图标**） | `JudgeArea`（自绘） | 需新增 `judgeArea` | ★当前模型无判定区字段（见 G-06） |
| F-29 | 对局 | 手牌区（**大图** + 无图占位 + 可出高亮 + 选中态） | `HandCardsView` | `handCards`（`HandCardsModel`：`nameCn/suit/rank/type/code/playable/groupId`） | 高亮只能来自 `playable` 或 `queryLegalCards()`，禁止 QML 自判 |
| F-30 | 对局 | 回合 / 阶段指示（准备→判定→摸牌→出牌→弃牌→结束）；**他人座位 `SeatTurnStrip`：带光效阶段文字紧贴在倒计时条上方，条在武将图下方并留呼吸空间（8.2.4）** | `PhaseIndicator`（中央区概览）+ `SeatTurnStrip`（座位主视觉，自绘） | `turnSeat` / `phaseId` / `askTimeMsDefault`（C-04） | `Phase` 枚举见 `sgs/event.h` |
| F-31 | 对局 | 两类计时条：① Ask 浮层权威倒计时（本人，`timeout_ms`）；② **所有他人座位的 `SeatTurnStrip` 倒计时条**（8.2.4，**官方标准：与服务端权威同步、显示剩余秒数**） | `CountdownBar` / `SeatTimerBar`（自绘） | `currentAsk.timeout_ms`（G-01）/ **`askState`（AskStatePush，C-06 服务端补丁）** / `askTimeMsDefault`（C-04 兜底） | 单调钟递减、超时态；★`AskPush` 私有信息不广播，另发脱敏状态推送 |
| F-32 | 对局 | 托管开关与托管态展示 | `TrusteeButton` | `requestToggleTrustee(bool)`（0x1204）+ `trustee` | 与本地 AutoPlay 是两条路径，禁止混用（12.3） |
| F-33 | 对局 | 状态标记（横置 / 翻面 / 托管 / 逃跑 / 离线） | `StatusMarks`（自绘） | `chained` / `flipped` / `trustee` / `fled` / `online` | 全部自绘，不用图片 |
| F-34 | 对局 | 合法目标高亮（点击卡牌后可选目标发光） | `SeatView` 高亮态 | `queryLegalTargets(cardId)` | 禁止 QML 计算距离/范围 |
| F-35 | 交互 | Ask 面板工厂（按 `ask_type` 分派） | `AskPanelFactory` | `currentAsk.type` | 0–18 + `MOUYI=0x40`/`MISSION_CHOICE=0x41` 预留 |
| F-36 | 交互 | 目标选择（min/max 约束、多目标） | `AskTargetPanel` | `target_min` / `target_max` / `options[].target_seat` | |
| F-37 | 交互 | 选牌与转化技（回传 `viewas_skill`）、多牌分组（`group_id`） | `AskCardPanel` | `options[].card/viewas_skill/group_id` | 回传必须原样带 `chosen_skill`（S5.4） |
| F-38 | 交互 | 选将（候选武将卡 + 技能名/描述 + 势力/血量） | `HeroPickPanel` | `hero_candidates` + `hero_db` | 候选按 `hero_id` 字典序，下标稳定 |
| F-39 | 交互 | 通用降级面板（未知 `ask_type` 也能操作） | `GenericAskPanel` | `options` + `min_choose/max_choose` | ★新增 Ask 类型时 UI 不登记也必须可用 |
| F-40 | 交互 | Ask 超时 / 已被应答的表现（不可再点） | `AskPanel` 禁用态 | `0x1110 AskTimeoutPush` + `EVT_ASK_ANSWERED` | |
| F-41 | 表现 | 事件动效（21 类 `EVT_*` → 动画映射） | `EventFxLayer` | `eventPushed(evt)` | 映射表见附录 B |
| F-42 | 表现 | 战报日志（逐条滚动） | `BattleLogPanel` | `ChatListModel::appendBattleLog`（`0x1112 GameLogPush`） | `gameLogReceived(seq,text)` |
| F-43 | 表现 | 系统提示 / 一致性软告警 | `Toast` | `errorOccurred` / `askConsistencyWarning` / `snapshotFpMismatched` | 软告警不阻断对局 |
| F-44 | 结算 | 结算面板（胜负阵营 + 逐座位身份/积分/逃跑） | `ResultPage` | `gameOver(result)`：`winner_side` + `results[]` | 0=主忠 1=反贼 2=内奸 3=平局 |
| F-45 | 结算 | 返回房间 / 再来一局 | `ResultPage` | 普通场：回 PREPARING 再 `setReady`；PVE：重发 0x1050 | 两条分支不可复用（7.3.2） |
| F-46 | 大厅 | 排行榜页（Top100 / 自己 / 周边） | `RankPage` | 同 F-13 | |
| F-47 | 大厅 | 公告页 | `AnnouncePage` | 同 F-12 | |
| F-48 | 大厅 | 聊天（世界 / 房间 / 私聊） | `ChatPanel` | `sendChat(channel,msg,toPlayer)` + `chatMessages` | `allow_chat=false` 时隐藏输入 |
| F-49 | 录像 | 回放界面（倍速 / 单步 / 按回合跳转 / 战报导出） | `tools/sgs_replay_viewer` | `modules/replay`（`sgsr_format.h`） | 总体方案书 12.5 已定"面向人工的图形化回放查看工具（S10 期做）" |
| F-50 | 通用 | 设置页（连接默认值、录像开关、皮肤目录、窗口/分辨率） | `SettingsPage` | `recordEnabled`、`SGS_ART_DIR` | 心跳间隔/超时**不允许 UI 覆盖**（12.2 配置一致性红线） |
| F-51 | 通用 | 多分辨率 / 窗口自适应（1280×800 基线，四区比例自适应） | `main.qml` + `SgsTheme` + `SeatRing` | — | 缩放以主题尺寸表为唯一来源；四区几何见 4.5.5 |

### 1.3 三条硬约束（用户指定）与总体方案书红线的对应关系

| 用户约束 | 本文落地口径 | 对应总体方案书红线 | 违反判据（可被脚本静态检出） |
|---|---|---|---|
| ① 界面与游戏逻辑**完全**解耦，按 Qt 标准实现 | QML 只做表现；所有规则/合法性一律走 `GameClient` 的 `Q_INVOKABLE` 透传到 `sgs_core::Query`；`modules/game` 严禁 Gui/Quick/Widgets | 12.1、12.4.1 五条技术约束、2.6.3 | QML 目录内出现规则表达式（`sgs`/`ask_type` 数值分支/牌 id 字面量/距离计算）；`modules/game/CMakeLists.txt` 出现 Quick/Gui/Widgets |
| ② 除**武将框大图**与**手牌区大图**外一律不用图片 | 血条、倒计时、身份按钮、技能/状态标记、装备、判定图标、花色点数一律自绘（QtQuick `Shape`/`Canvas`/`Item` 组合）或字体字符；图标字体为可选增强。★音频 / 主题包 / 字体不属于位图，按 3.6 白名单与 A.5 兜底矩阵管理 | 2.5 三级选型（L1 Qt 官方能力优先，不自造轮子） | `resources/` 下出现除 `images/heroes/**`、`images/cards/**` 之外的位图；`qrc` 引用 png/jpg 违规路径 |
| ③ 目录结构行业规范，图片存放规范 | 见 1.4（UI 侧内部细化）；★**源码目录 / 编译目录 / 安装目录 / 运行时布局的唯一权威定义在总体方案书 2.6.4 / 2.6.1 / 2.6.5，本文引用不重复定义**；资源与代码分离、`qml/` 按 页面/组件/控件/主题/面板 分层、资源按类型分目录并统一 qrc 前缀 | **总体方案书 2.6.4 / 2.6.5 / 2.6.1 / 12.7** | 目录树与本文 1.4 不一致；QML 文件散落在 `apps/sgs_qt/` 根；`CMakeLists.txt` 出现任何构建 / 安装目录字面量 |
| ④ 后期加玩法/武将/卡牌后界面要适配；无头能力扩展后界面要同步 | 见 1.5 与第 13 章：契约只增不改 + 数据驱动 + 未知枚举降级 + 契约一致性 CI 断言 | 12.4.1 契约冻结（SemVer）、12.8 阶段 C | 演练用例 EXP-01…EXP-05 任一条失败 |

### 1.3.1 官方标准优先原则

1. **判定顺序**：凡涉及玩法可见性、信息呈现、对局节奏的界面项，一律先以**游卡《三国杀 Online》十周年版本**为行业标准；再看服务端插件 / 无头客户端当前实现；**两者冲突时以官方标准为准**。
2. **能力边界（判定基准）**：服务端主框架已锁定、非必要不修改。判定「本项目支不支持」一律以 **框架接口 + `proto/framework/*.proto` 字段** 为唯一依据，主框架已提供：`IGalaxyService::broadcastRoom` 三个重载（`IGalaxyService.h:55-57`，注释 `:53` 明确可在 global strand **或对应 room strand** 调用）、`broadcastGlobal`(:58)、`sendMessage`(:54)、`startTimer(roomId,ms,repeat)` / `cancelTimer`(:66-67)、`getRoomMetadata` / `setRoomMetadata`(:124/:88)、`getPlayerIp`(:131)、`getPlayerProfile`(:149)、`getScore` / `getScoresBatch`(:106/:111)、`kickPlayerFromRoom`(:84)，以及 `CreateRoomRequest.metadata`（≤4096B）/ `label`（≤256B）扩展通道与 `on_before_player_enter_room`（global strand 同步、`return 0` 拒绝）入房钩子。修正必须落在这些能力范围内，不引入框架之外的新机制、**不改框架主体**。
   ★**禁止把「插件当前未实现」表述为「框架不支持」**：凡主框架提供原语、只差插件补一段代码的，按第 3 条登记为缺陷或可补项，不得以「当前契约下做不出来」结案。
3. **登记方式**：与官方标准冲突且主框架支持修正的，登记为 **服务端缺陷（D-xx）**，写进 2.7 C 表与 14.7 服务端待办，给出补丁设计、双端契约增量、验收编号与并行排期。
4. **降级定位**：缺陷补丁完成前允许客户端按降级链先跑通，但文档必须明确标注「**临时降级，非达标态**」，并给出补丁到位后自动取消降级的切换点；最终交付前 D-xx 必须关闭。
5. **★代码可改性边界（与总体方案书 2.6.0 一致）**：**服务端主框架 `src/**`、`sdk/sdk-cpp/**`、`cmake/**` 冻结**，基本不再修改；**三国杀服务端插件 `examples/sanguosha_cpp_plugin/**` 可补充与修复**（实现正确性以官方标准判定，D-xx 缺陷在此层补）；**客户端 `examples/sanguosha_client/**`（含无头端 `apps/sgs_headless`）可补充与修复，UI 主体在此层新增**。方案与编码必须以这些已落地源码为参考（协议、Ask/Event、handler 表、字段号、错误码、版本号以其为准），但不得靠改框架主体绕过缺陷；`GameClient` 与 `MockGameClient` 双实现同 PR 同步。
6. **★UI 视觉唯一权威**：控件、样式、背景色、配色、字号、控件状态一律以**游卡《三国杀 Online》十周年版本**为准，落到本文 **3.8.5（全量控件）/ 3.8.6（19 行页面级矩阵）/ 3.8.7（单 JSON 主题包）/ 3.8.8（九个自绘国风构件）**。任何页面不得在正文中另写色值字面量；改配色只替换 `resources/theme/*.json` 一个文件（V3-25）。总体方案书不另行定义 UI 视觉，13 章矩阵只留指针。

**D-01：Ask 状态未向其他座位广播 → 他人出牌倒计时不可见**（★**第 2 章已关闭**：补丁见 2.7 C-06、8.2.4、14.7 S-9，收口复核见 V14-5）。
**D-02：等待房未准备座位的倒计时未广播 → 全场看不到某人还剩多少准备时间**（★**第 6 章已关闭**：补丁见 6.3.2、2.7 C-12、14.7 S-14，收口复核见 V14-7）。
**D-03：`step_degrade()` 第三段无条件主动 `dismissRoom()` 解散整个房间 → 官方标准是「请离该未准备玩家（含房主）、房间继续等待；被请离者是房主时下一人自动接任房主；只有房间空了或 PREPARING 长时间无人开局才自然解散」**。该分支与「未准备者是否房主」无关：`room_on_tick()` 的未准备分支传 `skip_kick_stage=false`、房主不开始分支传 `true`，两者最终都落到同一个 `dismissRoom`。主框架已完整具备「单人离场 + 房主自动转移 + 空房 / 超时自然解散」能力，属插件实现缺陷（补丁见 6.3.2、2.7 C-14、14.7 S-19）。★D-01 已于第 2 章关闭，V14-5 改判收口复核；★**D-02 / D-03 已于第 6 章随房间链合流并切达标态**（V6-24 / V6-28 全绿，M6-7 / M6-8 自动化通过，6.3.2 临时降级已取消），V14-7 / V14-8 同样改判第 14 章收口复核。

### 1.4 目录结构规范（强制）

★**权威归属（不可协商）**：客户端**源码目录规范、构建目录、安装目录、安装根（即运行时根）目录结构**的唯一权威定义是《三国杀卡牌游戏总体开发方案书》**2.6.4 / 2.6.1 / 2.6.5 / 12.7**：安装目录与运行时目录是**同一个目录**，不存在独立的 `runtime/` 子层；★**通用规则**——除服务器列表外，所有配置文件、资源文件、以及客户端运行所需的其它随安装分发的文件，**源码树是唯一核心源**，要改动一律先改源码目录再按 2.6.1 安装过去，**禁止直接编辑安装目录内任何配置 / 资源文件**；★**唯一例外**——服务器列表 `servers.json` 源码出厂只放 1 条本地默认服务器，用户后续增改删不写回源码目录、也不写安装目录，只写用户态文件（1.4 / 5.1 / 总体方案书 2.6.5）：

| 项 | 标准值 / 权威章节 |
|---|---|
| 源码树 | `examples/sanguosha_client/`（总体方案书 **2.6.4**，按表现层/业务层/通信层/规则层/第三方/资源/测试/文档分层） |
| 编译（构建）目录 | 标准值与完整命令见总体方案书 **2.6.1 阶段五 / 12.7**；由命令行 `-B` 指定，`CMakeLists.txt` 禁止写死，本文不重述 |
| 安装目录 | 标准值与完整命令见总体方案书 **2.6.1 阶段五 / 12.7**；由命令行 `--prefix` 指定，禁止写死，本文不重述 |
| 安装根 = 运行时根 | 安装目录与运行时目录是**同一个目录的两种叫法**（总体方案书 2.6.5 唯一定义，无独立 `runtime/` 子层）：含**安装时落盘清单**（`bin/` / `config/` / `share/sanguosha/` + 五个规则 JSON + 主题、位图、音频、字体，均为只读部署副本；`config/servers.json` 出厂 1 条本地默认服务器）与**运行时自动生成清单**（`logs/` / `replays/` / 用户态 `servers.json`）、源码唯一核心源与服务器列表例外、只读划分、路径解析、零资源可跑、平台运行库，本文引用不重述 |
| 构建类型 | 见总体方案书 **2.6.1**：全链路一律 `Release`；Debug 构建留待后续独立验证，本文不另写命令 |

★本文 1.4 **只定义 `apps/sgs_qt/` 与 `resources/` 的 UI 侧内部细化**，不得另写编译/安装目录、不得把 `-B` / `--prefix` 写进 CMake；构建命令、安装布局、`.gitignore` 覆盖、CMakeLists 顶层片段一律引用总体方案书，避免两份文档分叉。


```
examples/sanguosha_client/apps/sgs_qt/          # 源码树内（构建/安装产物绝不写入，见总体方案书 2.6.4）
├── CMakeLists.txt                    # find_package(Qt5 5.15.2 COMPONENTS ... Gui Qml Quick QuickControls2 Multimedia)
│                                     #   + qt5_add_resources(qml/qml.qrc) + qt5_add_resources(resources/resources.qrc)
│                                     #   ★Multimedia：SgsAudioProvider/SgsAudioFallback 的 QAudioOutput push PCM（3.9.4）
│                                     #   ★禁止出现任何构建 / 安装目录字面量（总体方案书 2.6.1）
├── main.cpp                          # 唯一 QML 注册入口（GameClient / SgsArtProvider / SgsAudioProvider / SgsTheme）
├── audio/                            # ★表现层音频实现（不进 modules/game，不违反 1.3 解耦）
│   ├── SgsAudioProvider.h/.cpp       # QML 单例：分组音量、并发/打断、资源查找（链接 Qt5::Multimedia）
│   └── SgsAudioFallback.h/.cpp       # 程序合成默认音（PCM），零音频文件依赖
├── qml/
│   ├── qml.qrc                       # ★保留既有文件与 prefix "/qml"（S9-G02 静态检查依赖 qml/main.qml 路径）
│   ├── main.qml                      # ApplicationWindow + 页面路由（StackView/Loader）
│   ├── theme/
│   │   ├── SgsTheme.qml              # 只读单例：语义令牌 → 当前主题包（颜色/字号/间距/圆角/动效/比例，唯一来源）
│   │   └── SgsIcons.qml              # 自绘图标字符表（花色/身份/装备/判定/状态的字形与绘制入口）
│   ├── controls/                     # 与业务无关的通用自绘控件 + ★官方国风自绘构件（3.8.8，零位图）：
│   │                                 #   GiltFrame / PlaqueTitle / GiltButton / SealTag / InkScene / CornerFlourish
│   │                                 #   / 滚动条 / 复选 / 单选 / 下拉 / 开关 / Tab / Tooltip / 抽屉 / 加载态
│   ├── components/                   # 业务组件（SeatView/SeatRing/HpBar/CountdownBar/RoleBadge/JudgeArea/
│   │                                 #   EquipArea/HandCardView/CardFrame/StatusMarks/PhaseIndicator/HeroSilhouette/
│   │                                 #   SeatTurnStrip（8.2.4：阶段文字+倒计时条紧挨的复合控件）…）
│   ├── panels/                       # Ask 面板族 + 各业务面板
│   ├── pages/                        # 15 个页面（ServerSelectPage/LoginPage/RegisterPage/
│   │                                 #   ModeSelectPage/ModeLobbyPage/RoomPage/GamePage/
│   │                                 #   ResultPage/RankPage/AnnouncePage/ReplayPage/
│   │                                 #   SettingsPage/ProfilePage/HeroPickPage/MatchPage）
│   ├── dialogs/                      # PveSetupDialog（人机设置，7.1.2）/ HeroPicker（点将禁将弹窗，7.1.2.1）/ CreateRoomDialog / PasswordDialog
│   │                                 #   / PlayerInfoCard（★竞技场占位不另建 Panel：MatchPage.qml
│   │                                 #     内含 pve / comingSoon 两态，7.2；详见 UI 方案书 1.4）
│   ├── fx/                           # EventFxLayer / FxRegistry / 逐牌与技能动画（10.3，零位图）
│   └── js/
│       ├── i18n.js                   # ★唯一文案主表：promptMap / optionLabelMap / reasonMap / msgIdMap（C-02 补齐，与 reasonMap 分表；2.5）
│       ├── format.js                 # 纯展示工具（时间/昵称省略/牌名排版），★禁止任何规则判断
│       └── identity_table.js         # 身份配比展示镜像表（5.5.1）
├── resources/
│   ├── resources.qrc                 # prefix "/art" "/audio" "/theme" "/fonts" "/data"（与 2.3 第 3 条一致）
│   ├── images/                       # ★用户资源①：位图（仅 heroes/** 与 cards/** 两类白名单，可整体缺失）
│   │   ├── heroes/<pack>/            # 武将框大图：heroes/standard/liubei__standard.png
│   │   └── cards/<pack>/             # 手牌大图：cards/standard/sha.png
│   ├── audio/                        # ★用户资源②：音频（可整体缺失）
│   │   ├── bgm/<id>.ogg              # 背景音乐（长，循环）
│   │   ├── sfx/<id>.ogg              # UI / 出牌 / 判定 / 伤害等音效（短）
│   │   ├── voice/<heroId>/<clipId>_<nn>.ogg   # 武将台词（技能 / 阵亡 / 胜利 / 登场）
│   │   └── subtitles.json            # 可选台词字幕（缺失即不显示字幕）
│   ├── theme/                        # ★用户资源③：主题包（可整体缺失）
│   │   ├── default.json              # 内置默认主题（程序自带，不属用户资源；改配色只改这一个文件）
│   │   └── <name>.json               # 用户/美术替换用主题包，见 3.8.7
│   ├── fonts/                        # ★用户资源④：可选内嵌字体，未内嵌回落系统字体
│   └── config/                       # ★随安装分发的只读配置（源码唯一核心源；服务器列表是唯一用户态例外）
│       ├── servers.json              #   出厂 1 条本地默认服务器；不进 qrc；用户态副本由程序生成（5.1）
│       └── mode_ui.json              #   场次级用户可设参数白名单（6.1.0）；不进 qrc；运行时只读
└── (data/ 由 CMake 安装期 install() 从 sgs_core/data 落盘到安装根 share/sanguosha/data/，见 2.3 / 总体方案书 2.6.5)
```

**运行时落位**：上表 `resources/` 是**源码树内配置、资源及客户端运行所需分发文件的唯一核心源**（服务器列表是唯一例外，见下）；安装时以只读部署副本落到安装根 `config/servers.json`、`config/mode_ui.json` 与 `share/sanguosha/`（含 `data/` 五个规则 JSON、`theme/`、`images/`、`audio/`、`fonts/`），**安装目录内文件禁止直接编辑、程序不得写入**；运行时由程序生成的只有 `logs/`、`replays/` 与用户态 `servers.json`（`QStandardPaths::AppConfigLocation` / `SGS_CONFIG_DIR`）。完整清单、路径解析与查找优先级一律以总体方案书 **2.6.5** 为准，本文不重述；qrc 内嵌为只读兜底，任何用户资源整体缺失仍能跑完整一局（3.5 / A.5.1）。

**资源命名与推荐规格（强制，全部按游卡官方参数）**

| 类别 | 存放路径 | 文件名规范 | 推荐像素 / 目标宽高比 | 格式 | 程序处理 |
|---|---|---|---|---|---|
| 武将图 | `resources/images/heroes/<pack>/` | `<base>__<pack>.png`（`hero_id` 的 `@` 转义为 `__`，如 `guanyu@standard` → `guanyu__standard.png`） | 推荐 **900 × 1200**；目标比例 **`r_h` = 3:4（0.75）** | PNG（可带 alpha） | 任意源比例按 **3.4 裁剪算法**归一化到 3:4，再等比缩放；缺图走 3.5 兜底 |
| 卡牌图 | `resources/images/cards/<pack>/` | `<code>.png`（`code` 取自 `sgs::CardSpec::code`，如 `sha.png` / `shan.png` / `tao.png`） | 推荐 **620 × 870**；目标比例 **`r_c` = 62:87 ≈ 0.7126**（官方标准版 6.2cm × 8.7cm） | PNG | 同上归一化到 62:87；缺图走 3.5 兜底 |
| BGM | `resources/audio/bgm/` | `<id>.ogg`，如 `bgm_hall.ogg` / `bgm_game_identity.ogg` / `bgm_victory.ogg` | 44.1kHz / 立体声 / 循环点由文件名后缀 `_loop` 标注 | OGG（或 WAV） | 缺失 → 静默或程序合成环境音（3.9.4） |
| 音效 | `resources/audio/sfx/` | `sfx_<域>_<动作>.ogg`，如 `sfx_card_sha.ogg` / `sfx_ui_click.ogg` | 44.1kHz / 单声道 / ≤ 1.5s | OGG（或 WAV） | 缺失 → 程序合成短提示音（3.9.4） |
| 武将台词 | `resources/audio/voice/<heroId>/` | `<heroId>__<clipId>_<nn>.ogg`，`clipId` ∈ `skill_<skillId>` / `death` / `win` / `enter`；`nn` 为 01 起的多条随机序号 | 44.1kHz / 单声道 / ≤ 4s | OGG（或 WAV） | 缺失 → 「中文文字字幕 + 短提示音」，绝不伪造人声（3.9.4） |
| 主题包 | `resources/theme/` | `<name>.json` | 语义令牌全集，见 3.8.7 | JSON（UTF-8） | 缺失 / 字段缺失 → 回落内置 `default.json`（3.8.7） |
| 字体 | `resources/fonts/` | `*.ttf` / `*.otf` | 中文正文 + 等宽数字 | TTF/OTF | 缺失 → 系统字体回落（V11-6） |
| 服务器列表 | `resources/config/servers.json` | 单文件，UTF-8 JSON（5.1） | **出厂 1 条本地默认服务器**；schema 见下 | JSON | 缺失 / 非法 → 逐条跳过 + 内置默认条目兜底，不崩溃；用户增改删不写回此文件（唯一例外） |
| 场次 UI 白名单 | `resources/config/mode_ui.json` | 单文件，UTF-8 JSON（6.1.0） | 每个 `mode_id` 的 `exposed_params[]` / 默认值；随安装只读分发 | JSON | 缺失 / 非法 → 回落代码内默认白名单，不崩溃；改动一律先改源码，再按总体方案书 2.6.1 阶段五重新安装 |

| 通用规则 | 内容 |
|---|---|
| 唯一访问入口 | 位图统一 `image://sgs/`（`SgsArtProvider`，3.4）；音频统一 `SgsAudio.play(id, group)`（3.9）；主题统一 `SgsTheme.color.*`（3.1）。QML **禁止**拼 `qrc:/art`、`qrc:/audio`、`file://` 路径 |
| 外部资源目录 | `SGS_ART_DIR` 指向与 `resources/` **同构**的目录（含 `images/` `audio/` `theme/` `fonts/` 子目录），命中则优先于内嵌资源；未设置或目录为空则回落内嵌 |
| 缺失兜底 | **位图**：provider 查不到 → 返回 1×1 全透明，占位画面由 QML 常驻底层自绘（`HeroSilhouette` / `CardFrame`，理由见 3.4）；**音频** → 程序合成默认音（3.9.4）；**主题** → 回落 `default.json`（3.8.7）。**任何用户资源整体缺失都不得导致崩溃、白屏、无声报错或布局跳动** |
| 资源打包 | `qt5_add_resources`（Qt 5.15 无 `qt_add_qml_module`）；`CMAKE_AUTORCC` 顶层已开 |

**服务器列表配置（多群主部署 · 单文件 JSON · 出厂默认 + 用户态例外 · 双通道维护）**

★**出厂基线唯一源是 `resources/config/servers.json`**，不再用 `QSettings` 存服务器条目（避免双源分叉）。★**2026-11-14 复审补正**：`lastServerId` 不另起 `QSettings` 键——「记住上次服务器」由用户态 `servers.json` 的 `defaultId` / `lastUsed` 承担，「记住密码」由独立用户态 `login.json` 承担；`QSettings` 实际只用于音量等 UI 偏好（`SgsAudioProvider`）。这样服务器相关状态只有一份权威文件，不产生双源分叉，红线「`QSettings` 不存服务器条目」不变。
★**唯一例外（准确合理）**：源码出厂文件只提供一条默认服务器；用户后续在 UI 或直接编辑用户态 JSON 的**添加 / 修改 / 删除一律不写回源码目录、也不写安装目录**，只写用户态 `servers.json`。出厂基线恒定、用户数据跨重装保留，两者互不污染（总体方案书 2.6.4 / 2.6.5）。除服务器列表外，其它配置文件、资源文件、以及客户端运行所需的其它随安装分发的文件**一律以源码目录为唯一核心源：先改源码，再按 2.6.1 安装过去**。

**字段 schema（出厂条目与用户态条目通用）**

| 字段 | 类型 | 说明 |
|---|---|---|
| `version` | int | 配置格式版本，当前 `1`；不认识的版本按缺省结构尽力解析并提示 |
| `defaultId` | string | 启动时默认高亮的条目 id（可空，空则取 `lastUsed` 最新） |
| `servers[]` | array | 服务器条目数组，顺序即列表初始顺序 |
| `servers[].id` | string | **唯一标识**（`srv_` + 自增或 UUID）；增删改按 id 定位，禁止用 name 匹配 |
| `servers[].name` | string | **服务器显示名**（群主/玩家自定义，对标官方大区名，如「官渡之战·某某服」）；列表与登录页/注册页/首页只显示此名，**不暴露 host/port** |
| `servers[].alias` | string | 可选合并/别名说明，如「2区/6区 合并」 |
| `servers[].host` | string | **IPv4 或域名**（支持 `game.example.com` / `192.168.1.10`，不支持带协议前缀与路径）；与 `connectToServer()` 冻结签名一一对应 |
| `servers[].port` | int | TCP 端口，1–65535 |
| `servers[].wsHost` | string | 可空；空则回落 `host` |
| `servers[].wsPort` | int | 可空（0）；0 则回落 `port` |
| `servers[].transport` | string | `tcp` / `ws`，与 `connectToServer()` 第 5 参一致 |
| `servers[].builtin` | bool | 可选；`true` 的内置条目**禁止删除**（仍可编辑，避免误删后空列表） |
| `servers[].lastUsed` | string | ISO-8601 本地时间，程序写回，供排序 |
| `servers[].reachable` | bool | 上次连接结果，程序写回，供在线绿点（`semantic.online`） |

**出厂默认条目（源码 `resources/config/servers.json` 的完整内容语义，只此 1 条）**

| 字段 | 出厂值 | 说明 |
|---|---|---|
| `version` | `1` | 配置格式版本 |
| `defaultId` | `"srv_01"` | 启动时默认高亮的条目 id（与出厂唯一条目一致；空则取 `lastUsed` 最新） |
| `servers[0].id` | `"srv_01"` | 唯一标识（`srv_` + 两位自增，与 `genId()` 同口径） |
| `servers[0].name` | `"本地服务器"` | **默认服务器显示名**（出厂唯一主文案；群主可改源码后重装，用户改则在用户态文件里改） |
| `servers[0].alias` | `""` | 出厂无别名 |
| `servers[0].host` | `"127.0.0.1"` | 本地回环地址 |
| `servers[0].port` | `7777` | 与插件 `config/server.json` 的 TCP 端口一致 |
| `servers[0].wsHost` | `""` | 空则回落 `host` |
| `servers[0].wsPort` | `7778` | 与插件 `config/server.json` 的 WS 端口一致 |
| `servers[0].transport` | `"tcp"` | 出厂默认 TCP |
| `servers[0].builtin` | `true` | 禁止删除，避免空列表 |
| `servers[0].lastUsed` / `reachable` | `""` / `false` | 程序写回；出厂预置空值，避免 QML 侧读到 `undefined` |

★代码内第 4 级内置兜底条目与出厂基线**同内容**（本地服务器 / 127.0.0.1 / 7777 / 7778 / tcp），不得出现两份不一致的默认。

**两条维护通道（必须同时可用）**

1. **直接改 JSON（两条合法路径，均不碰安装目录）**：① **分发级（改出厂基线，仅群主/发布者）**：改**源码树** `resources/config/servers.json`，改完按总体方案书 **2.6.1 阶段五** 重新构建 + 安装，安装根 `config/servers.json` 只读副本被覆盖生效；② **本机运行级（用户日常增改删，唯一例外）**：编辑用户态 `servers.json`（`QStandardPaths::AppConfigLocation` / `SGS_CONFIG_DIR`），运行中提供「重新读取配置」按钮（不做文件监听，避免跨平台 watcher 复杂度），改完点一下即生效，**不写回源码目录**。★**禁止**直接编辑安装根 `config/servers.json`——它是只读部署副本，改动不回写源码且下次安装必然被覆盖（总体方案书 2.6.5）。
2. **UI 增 / 改 / 删**：`ServerSelectPage` 每行右侧「编辑」「删除」图标按钮，底部「添加服务器」折叠表单（`ServerEditDialog`）；删除需二次确认且 `builtin=true` 禁止删除；保存用 **`QSaveFile` 原子写**（临时文件 + `commit()`），UTF-8、2 空格缩进、保留未知字段（向前兼容），**只写用户态 `servers.json`**（`QStandardPaths::AppConfigLocation`，或 `SGS_CONFIG_DIR` 指定目录），**绝不写源码树、绝不写安装根 `config/`**；写成功后立即刷新列表并写回 `lastUsed` / `reachable`，**不重启**；重新安装不覆盖用户态文件。★用户改动不写回源码目录是**设计内的唯一例外，准确合理**（总体方案书 2.6.4 / 2.6.5）。

**启动读取顺序**：`SGS_CONFIG_DIR/servers.json`（用户态）→ `QStandardPaths::AppConfigLocation/servers.json`（用户态）→ **安装根 `config/servers.json`**（源码基线只读副本）→ 内置默认条目（代码内最小一份，与出厂基线同内容：`本地服务器` / `127.0.0.1` / TCP `7777` / WS `7778`）。★缺文件、JSON 解析失败、单条字段非法 → **逐条跳过非法条目**并 Toast「服务器列表有 N 条配置无效，已忽略」；全部无效时启用内置默认条目并自动展开「添加服务器」表单，**不得崩溃、白屏或空列表无引导**。

★服务器列表是**客户端本地配置**，不进协议；账号归属各自服务器，不同服务器之间不互通（4.5 / 5.1）。★它是「改文件一律改源码后安装」这条通用规则的**唯一例外**，用户态增改删不回写源码；其它所有配置 / 资源 / 运行所需分发文件仍以源码目录为唯一核心源（总体方案书 2.6.5）。

### 1.5 实施顺序总览

章节按**实施先后**编排，每章自带验收步骤（第 N 章的验收记为 `VN-x`），且**每章必须按 1.5.1 的推进步骤做完、测试、确认签字后才能进入下一章**（循序渐进，禁止跳章、禁止带病推进）。

| 章 | 主题 | 主要交付物 | 依赖 | 关键验收 |
|---|---|---|---|---|
| 2 | 契约补齐与 GUI 数据通道 + **文案层** | `modules/game` 表现侧字段（G-01…G-19）、QML 入口、数据加载、资源打包、**`i18n.js` 映射表**、C-01…C-06 补充项（含 D-01 双端契约） | 无（先做，否则后续全绑不上） | 契约脚本 + 无头回归不回归 + 真实联机断言 + 文案差集为空 + **V2-20…V2-25** |
| 3 | 设计系统、自绘资源、**图片红线**、**主题包配色**与**音频/兜底体系** | `SgsTheme`（含比例常量 / 主题包加载 / 页面级样式矩阵）、自绘控件集、`FontFx`、`SgsArtProvider`（含裁剪归一化）、**`SgsAudioProvider` + 程序合成默认音**、资源白名单与兜底矩阵 | 2 | 图片白名单 + 无图兜底 + 主题包零代码换色（V3-9/10）+ 零资源完整跑一局（V3-12/13）+ 裁剪归一化（V3-14） |
| 4 | 骨架与 Mock 联调（阶段 A 收口） | `main.qml` 路由（含服务器选择 / 注册 / 首页 / 模式大厅 / **选将**五态）+ `MockGameClient` 全界面跑通与**选将期假 `currentAsk`（type=17）** + **Mock 侧 C-01…C-03 六类假事件与真实解码同契约** + **全部页面几何骨架（4.5）** + 主题包/音频单例接入占位 | 2、3 | qml 预览 + 契约一致性断言 + V4-10 四档分辨率 + V4-14 四区几何 + V4-18 两级页面 + V4-21 选将路由 |
| 5 | 服务器选择 / 登录 / **注册** / 账号 / 公告 / **聊天区** | F-01…F-06、F-12、F-47、F-72、F-74、**F-48 右侧常驻聊天区（5.5）** | 4 | 选服→建连→登录/注册全链路 + 错误码提示 + V5-8 两框与 tab |
| 6 | **首页模式选择 / 模式大厅**与房间（普通场） | F-07…F-11、F-14…F-19、F-46、F-48、F-73、F-75 | 4、5 | 大类大按钮→大厅三页签→房间列表浮层→8 人建房→准备→开局 GUI 冒烟 |
| 7 | 人机对战（PVE）/ 竞技场占位 | F-20…F-23 | 11 | PVE 设置入口 + 匹配 AI 画面 + 单实例整局 + 竞技场漂亮占位 |
| 8 | 对局主界面 + **技能展示区** + **指示线/出牌动画/操作按钮组** | F-24…F-34、F-52、F-59、F-77；**官方十周年分区座位算法（3–8 人）、武将卡 / 装备 / 手牌 / 操作列内部布局（8.1–8.8）、官方动画与按钮样式（3.7 / 8.8.1 / 10.3.4）、他人倒计时达标态（8.2.4 + 第 2 章已落地的 `askState`）** | 6、G-12、**C-06 / D-01（第 2 章已落地）** | 一整局 GUI 对局可视化核对 + 技能区数据一致 + **V8-23…V8-46**（含 V8-45/46 官方倒计时与隐私） |
| 9 | Ask 交互体系 | F-35…F-40 | 8 | 全 AskType 面板 + 未知类型降级 |
| 10 | 事件表现层（**流程表演**）、战报与**配音插入点总表** | F-41…F-43、F-55、F-57；**10.5 配音插入点总表（只登记触发点，不重复定义资源）** | 8 | 流程表演逐项核对 + fx 层不越权 + 战报 + V10-14…V10-17 配音验收 |
| 11 | 结算与通用页面 | F-44、F-45、F-50、F-51 + **设置页主题选择与三组音量**（11.3） | 9 | 结算面板 + 多分辨率 + 字体兜底 |
| 12 | 录像回放界面 | F-49 | 8 | 回放对拍 + 倍速/单步（回放默认静音） |
| 13 | **客户端侧扩展落地手册** | 文档分工（13.0）+ UI 扩展清单(13.1) + **无头端扩展(13.2)** + 同步机制(13.3) + EXP-01…EXP-10 | 全部 | 不改 UI 代码完成扩展演练 + Mock 契约同步 |
| 14 | 验收体系与实施纪律 | 脚本、CI 分层、正式 Release 构建验证（总体方案书 2.6.1 / V4-1） | 全部 | — |

> ★**移动端不在本期实现**：Qt 5.15.2 的跨平台能力保留后期编译可能，但当前阶段一律先按桌面端验证；桌面端不同尺寸与高 DPI 的适配结论见 11.4，移动端障碍与预留约束见 11.4.2，不改变本表实施顺序。
> ★**布局规格不设独立章节**：视口与比例常量在 3 章、全部页面几何骨架在 4.5、聊天区数据在 5.5、对局各控件内部布局在 8 章对应小节，11.4 只收口窗口行为与字体兜底。实施顺序按「主题与比例（3）→ 页面几何骨架（4）→ 登录链与聊天区数据（5）→ 首页/模式大厅数据（6）→ 对局控件（8）」分层推进，后续章节只填内容、不改前序几何，不出现跨章返工；F-51 的自适应几何在第 4 章骨架阶段即已落地，第 11 章负责验收集合与字体兜底，不构成顺序倒置。★第 8 章只落位操作控件的几何与启用条件占位，确定 / 取消 / 结束的应答构造在第 9 章接入，二者共用第 2 章已补齐的 `currentAsk` 契约，布局不因第 9 章改动而返工。
>
> ★**第 2 章是 UI 的数据契约基础，不是一道"完工闸门"**：G-01…G-19 已在基线源码落地；2.7 C 表的 C-01…C-06（含 C-06 / D-01 服务端 `AskStatePush` 脱敏广播）**已在第 2 章全部补齐**，协议 MINOR 递增到 `1.2`，`MockGameClient` 同契约补了 21 码假事件与假 `AskStatePush`，L1 静态验收全绿、无头回归不回归；第 4 章只做 Mock 全界面联调验证。**D-01 的服务端缺陷已关闭**（1.3.1），8.2.4 的 `askState` 权威时间源就绪，第 8 章只需把 `SeatTimerBar` 的绑定切到达标态并做真机实调（V8-45/46）。后续若再发现契约缺口，按 2.4「只增不改 + Mock 同步」纪律补充即可，不因章节编号而受限；契约只增不改（2.4）。
> ★**主题包、官方国风构件、配音体系、资源兜底统一在第 3 章一次性定义**：第 4 章只接单例与页面骨架、第 10 章只登记插入点、第 11 章只放设置项，任何后续章节不得另写色值、比例、音频路径或兜底分支，避免"改主题要改程序"。各页面 / 控件的官方标准值一律就地写在对应章节（3.8.x / 4.5 / 5.1 / 6.1 / 8.x / 10.5），不在文末另立决策表。
> ★**目录 / 编译 / 安装 / 运行时布局的权威在总体方案书 2.6.4 / 2.6.1 / 2.6.5**：第 3 章按总体方案书配置构建目录、第 4 章按其完成构建与安装并核对运行时布局；**编译 / 构建 / 安装的命令与标准路径只在总体方案书定义一次**，本文及后续章节一律引用章节号，不得重述命令、路径或构建类型；Debug 构建留待后续独立验证。

### 1.5.1 逐章推进步骤、测试与确认门禁（★循序渐进，未完成不得进入下一章）

**门禁通则（适用于下表每一行）**：① 按「推进步骤」列顺序做完本章全部交付物，**不得跳步**；② 跑完本章 `VN-x` 全部验收项（自动项脚本全绿、人工项逐条登记结论）；③ 过 14.1 的 L1/L2/L3 三层检查；④ `MockGameClient` 与真实 `GameClient` 双跑本章链路（第 4 章起）；⑤ 契约一致性脚本 V4-4 零差异；⑥ 按 14.10 填写**章节确认记录**（用户 / 负责人确认签字）；⑦ `git status` 工作区仅本章改动、无未登记文件（14.5）。**七项全绿才解锁下一章**；任一未过则留在本章修复并重测，禁止把未完成项带到后续章节。

| 章 | 推进步骤（按序，不可跳） | 本章验收判据 | 测试方式 | 确认门禁要点 | 解锁 |
|---|---|---|---|---|---|
| **2** 契约 / 文案 / 补充项 | ① 核 2.7 A 表基线落点 → ② 补 C-01 六个 `case` + C-02 `msgIdMap` + C-03 `em` 键 → ③ 补 C-04 `askTimeMsDefault` → ④ **C-06 / D-01**：`AskStatePush`(0x1114) 双端契约、脱敏广播与 Mock 假推送（服务端补丁按 2.7 展开实现） → ⑤ 协议 MINOR `1.2`、双端 `sgs_core` 同步 → ⑥ 跑 V2 全表（L1 静态 + L2 无头回归 + L3 契约侧人工审查） | **V2-1…V2-25 全绿**：自动项由 `test_s9_all.py` / `check_s10_ch2.py` / `check_i18n_keys.py` 判；依赖页面控件的人工项本章只判**契约侧**（L1 静态 / Mock / 无头快照），界面实调按 2.3 第 5 条顺延到页面所属章节复验 | L1 静态 + L2 无头回归 + L3 契约侧审查 | C-01…C-06 已补齐、Mock 同契约（属性 31 / 信号 51 / `Q_INVOKABLE` 41 零差异）；21 个事件码全放行；18 个 `msg_id` 全登记；`AskStatePush` 仅 field1..7 脱敏白名单；协议 `1.2` 三版本一致、双端 `sgs_core` 哈希一致、旧录像回放 `state_fp` 零漂移；★**D-01 服务端缺陷本章已关闭** | 3 |
| **3** 设计系统 | ① `SgsTheme` + `default.json` 单文件色板 → ② 3.8.5 控件样式 / 3.8.6 19 行页面矩阵 / 3.8.8 九构件 → ③ `SgsArtProvider` 裁剪归一化 → ④ `SgsAudioProvider` + 合成默认音 + 49 插入点占位（`Qt5::Multimedia`）→ ⑤ 3.7.4 动画性能红线落地 → ⑥ 全部资源兜底 → ⑦ **按总体方案书 2.6.1 阶段五的 Release 命令配置构建目录**（`CMakeLists.txt` 零写死路径） | V3-1…V3-26 | L1 静态（零 `#RRGGBB` / 零违规位图）+ L2 零资源跑一局 + L3 逐页截图 | 改配色只改一个 JSON、QML/C++ diff 为空；`images/` 只有两类位图；清空四类资源仍完整跑一局 | 4 |
| **4** 骨架 / Mock 联调 | ① `main.cpp` 高 DPI 属性 + 两个 qrc + 三个单例接入 → ② `main.qml` 状态机（含 `heroPicking` / `matching` 两个 UI 本地态）+ `StackView` + Toast/Dialog → ③ **15 个页面占位**（含 `MatchPage`）全部按 4.5 几何骨架落位 → ④ Mock 全链路假事件 / 假 Ask（含 `type=17`、C-01 六类、C-06 假 `AskStatePush`）→ ⑤ Mock↔真实切换机制与契约断言 → ⑥ **按总体方案书 2.6.1 阶段五完成 Release 构建与安装，核对 2.6.5 安装落盘 / 运行时生成两类清单** → ⑦ 四档视口逐页测量 | V4-1…V4-28 | L1 契约脚本 + L2 `QT_QPA_PLATFORM=minimal` 启动冒烟 + L3 四档分辨率人工 | **阶段 A 收口**：15 页可路由、Mock 走完「选服→登录→首页→身份局→建房→准备→开局→选将→对局→结算→回放」；四区几何 ±1dp；无写死 px；安装目录内运行时布局与 `data/` 文件清单符合总体方案书 2.6.5 | 5 |
| **5** 服务器 / 登录链 / 聊天 | ① `servers.json` 四级读取 + `SgsServerConfig` 单例 → ② 选服页增改删 / 点名即连 → ③ 两层版本门禁 → ④ 登录 / 注册 / 记住密码（只预填不自动登录）/ 改昵称（资料页）与改密（设置·账号安全） → ⑤ 公告 → ⑥ 聊天两框 + tab + 身份构成条 | V5-1…V5-20 | L1 配置静态检查 + L2 GUI 点击链路 + L3 真实服务端联机 | 域名/IP 双支持；未建连登录按钮禁用；服务器名不暴露连接串；账号按服务器隔离 | 6 |
| **6** 首页 / 模式大厅 / 房间 | ① `ModeSelectPage` 中央大类入口 + 右侧竖排 4 枚玉牌 + 左上个人中心 + 顶部公告横幅（与资料卡同一行居顶）→ ② `ModeLobbyPage` 窄标题栏 + 带边框 tab 控件（公共筛选区在 tab 右侧）+ 房间表（加密 / 锁定 / 状态徽 + 密码弹窗 +「将池」）+ tab 下方操作行 + 聊天气泡弹窗 → ③ 建房对话框（加密房密码 **C-07** + 出牌时长 / 允许聊天 / 允许旁观经 **C-11** 进房后落地）→ ④ 快速加入按 category 修正且无房不自动建房（**C-08**）→ ⑤ `RoomPage` 按 4.5.4 比例几何 + 座位卡锚定与样式矩阵 / `PlayerInfoCard` / `PrepareDeadlineBar` + `RoomInfoBar`（11 键 + 用将 / 用牌徽标 + 同 IP 逐座位达标 **C-09（P0）** / 用将用牌降级 **C-10** / 归零请离 **C-14（P0）**）+ 房间聊天 → ⑥ **S-14 / D-02 广播插件与 C-12 解码合流，倒计时切换为达标态**；**S-19 / D-03 删除主动解散分支补丁与 C-14 自动 `leaveRoom()` / OwnerChanged 刷新合流**（主框架零改动，请离单人含房主转移）→ ⑦ 排行榜 → ⑧ 6.1.2 表 19 项逐项对拍（含防占座单步直出、调试消息组、S-11…S-15 / S-18 登记） | V6-1…V6-32 | L1 入口静态核对 + L2 8 人建房→准备→开局冒烟 + L3 逐项人工 | 两级页面；无「有能力却点不动」的假按钮；`roomInfo.state/encrypted` 误用次数为 0 | 7 |
| **7** PVE / 竞技场 | ① **6.1.0 场次级白名单与 `mode_ui.json` 落地**（普通场 6 类 / PVE 6 类 / 竞技场 0 类，积分全站零暴露）→ ② `PveSetupDialog`（人数 / 时长 / 武将包 / 卡牌包 / 点将 / 禁将）+ **S-16 / C-13** 双端契约 → ③ **`MatchPage` 的 `pve` 态**（官方竞技场匹配界面形态，快速点亮 AI）与 `comingSoon` 态（漂亮占位 + 文字说明）→ ④ 大厅「人机对战」页签「开始对战」`createPveSessionWithConfig()`（设置 + 开始按钮形态）→ ⑤ PVE 单实例整局（复用选将 / 对局 / 结算）→ ⑥ 竞技场零 `0x1082` 核对 → ⑦ 无房间 / 无等待页概念核对 | V7-1…V7-11 | L1 白名单静态核对 + L2 PVE 整局与设置抓包 + L3 四档视口与占位画面人工 | 普通场无包类 / 积分入口、PVE 无等待页、竞技场点击不转圈、两套对话框按 `mode_id` 隔离 | 8 |
| **8** 对局主界面 | ① 3–8 人分区座位算法 + `SeatUnit`/`MyHeroFrame` → ② `SeatTurnStrip`（紧挨 + `breathGap` + 光效）→ ③ `HeroDetailCard`（8.2.5，hover 整卡武将详情）→ ④ 装备栏 / 手牌区 / toolRow（#193 行1）+ **`PromptStrip`（手牌区上方：阶段色标签 + 中文提示文字 + 倒计时条 + 按需按钮行）** + `SkillRail` 手牌区右缘竖排 + `MyHeroFrame` 最右势力名字横排半漏出（4.5.5 / 8.2.2 / 8.8.2）→ ⑤ 勾玉 / 手牌数 / 技能 chips / 指示线 → ⑥ 8.11 表 47 项逐项落位 → ⑦ **D-01 补丁已于第 2 章落地，此处把 `askState` 绑定切换到达标态并做真机实调** → ⑧ 处理区五态与动画层 | V8-1…V8-48 | L1 几何静态 + L2 Mock 3…8 人全档 + L3 真机 8 人局逐项核对 | **官方标准收口**：他人出牌时间全场可见且精确（V8-45）、广播不泄露暗牌（V8-46）、他人武将 hover 详情齐全（V8-47/48）；紧挨间距 0、`breathGap` 恒在；四档视口不散开 | 9 |
| **9** Ask 交互 | ① 9.2 面板工厂 19 类逐面板 → ② 应答构造红线（下标白名单）→ ③ 超时 / 已应答 → ④ 未知类型降级 | V9-1…V9-11 | L1 应答静态检查 + L2 全 AskType Mock + L3 真机逐面板 | 无禁用下标；未登记类型落 `GenericAskPanel` 不崩溃；英文 key 裸串 0 | 10 |
| **10** 事件表现 / 战报 / 配音 | ① `EventFxLayer` + `FxRegistry` 21 码 → ② 10.3.4 指示线与逐牌动画 → ③ 10.3.5 处理区五态 → ④ 战报方案 B → ⑤ 10.5 插入点 49 项挂 `SgsAudio` → ⑥ 解耦红线审查 | V10-1…V10-25 | L1 `qml/fx/` 越权扫描 + L2 事件队列 + L3 整局观感 | fx 层不读 `state_`、不调 `Query`；动画零禁用手段；音频零文件兜底；队列上限 32 | 11 |
| **11** 结算 / 设置 / 自适应 | ① 结算面板 + 再来一局 → ② 设置页（主题切换 / 三组音量 / `reduceMotion`）→ ③ 11.4 断点表与字体兜底 → ④ 渲染后端自动降级 → ⑤ 11.4.2 移动端 8 项障碍登记 | V11-1…V11-13 | L1 静态 + L2 四档 + 高 DPI 四档 + 渲染后端探测 + L3 人工 | 高 DPI 文字不虚；弱显卡自动回退软件渲染且不黑屏；主题切换不重建对局；移动端明确留作后期里程碑、不改本期桌面顺序 | 12 |
| **12** 回放 | ① `ReplayPage` 复用四区组件 → ② 倍速 / 单步 / 默认静音 → ③ `state_fp` 逐帧对拍 | V12-1…V12-6 | L2 回放自动化 + L3 人工 | 画面与实时对局一致；不显 Ask 面板与身份推测标注；fp 100% 对拍 | 13 |
| **13** 扩展手册 | ① 13.1 UI 扩展清单 → ② 13.2 无头端扩展清单 → ③ 13.3 同步机制 → ④ EXP-01…10 演练 → ⑤ **13.5 验收步骤** | V13-1…V13-5 | L1 EXP-08 静态 + L2 EXP-09/10 + L3 演练登记 | 不改 UI 代码完成一次扩展演练；两文档同 PR；Mock 契约同步 | 14 |
| **14** 验收体系收口 | ① 14.8 覆盖对拍 15 行逐项勾 → ② **V14-5 / V14-7 / V14-8 复核三条 D-xx 缺陷收口证据**（D-01 第 2 章、D-02 / D-03 第 6 章均已关闭） → ③ V14-1…V14-8 全绿 → ④ CI 三层归档 → ⑤ 14.10 门禁记录汇总 | V14-1…**V14-8** | L1+L2+L3 全量 + 发布前档 | **最终交付门禁**：所有 `VN-x` 全绿、D-01 已关闭（第 2 章）、D-02/D-03 已关闭、无待确认项、git 工作区干净 | 交付 |

★**两条轨道均已在第 2 章收口**：① C-01…C-05（纯客户端解码 / 属性 / 文案补充）与 `MockGameClient` 假事件在第 2 章内完成，第 4 章仅做 Mock 全界面联调验证；② **C-06 / D-01（服务端 `AskStatePush` 脱敏广播补丁）**已在第 2 章落地（消息号 `0x1114`、协议 MINOR `1.2`、双端契约与 Mock 同步），服务端缺陷已关闭（1.3.1 / 14.9），第 8 章只剩 `SeatTimerBar` 绑定达标态与 V8-45 / V8-46 真机实调。二者均不改变上述章节顺序；V14-5 由「关闭 D-01」改判「复核 D-01 收口证据与真机实调结论」。

### 1.6 补充功能项

1.2 之外的功能项如下（编号接续 F-52）：

| 编号 | 功能 | 数据源（已确认存在） | 落地章节 | 状态 |
|---|---|---|---|---|
| F-52 | **武将技能展示区**（技能名 / 类型 / 中文描述 / 主公技·锁定技标识） | `sgs::hero_def()` → `HeroDef::skills{id,name,locked,lord,desc}`；`heroes_standard.json` 的 `skill_defs[]` | 8.10（G-12 已落地，2.7 A 表） | 数据齐备，**本期必做** |
| F-53 | **卡牌描述 tooltip**（32 张卡官方中文说明） | 插件 `config/cards_desc_identity.json` | 8.x（G-13 已落地，2.7 A 表） | `cards_desc_identity.json` 已同步进 `sgs_core/data/`，`cardDesc()` 可读 |
| F-54 | **文案本地化层**（prompt / option_label / reason → 中文） | 服务端下发的英文 key（实测 28 个 prompt + 10 个 label + 十余个 reason） | 2.5 | **必做**：服务端下发的是英文 key，**禁止直接展示** |
| F-55 | **事件表现层**（摸牌/弃牌/出牌/拿牌/判定/技能/阵亡的表演） | `EVT_*` 21 类事件 + `reason` 字段 | 10.3（`qml/fx/`） | 流程级组织与文件落位见 10.3 |
| F-56 | **观星·牌堆顶排序面板** | `ASK_CHOOSE_OPTIONS{to_top,to_bottom}` + `api_reorder_deck` | 10.3 表 + `ReorderDeckPanel`（S10.1） | 选项下发已具备（G-09）；专用面板排期 S10.1，本期用 `GenericAskPanel` 降级 |
| F-57 | **拼点表现（预留）** | `EVT_PINDIAN`（协议有，`sgs_core` 无实现） | 10.3 + `PindianFx.qml` | 服务端未实现，UI 只预留 |
| F-58 | **视觉风格与动效体系** | — | 3.7 / 3.8 | 配色/质感/动效规范 |
| F-59 | **自己的技能标记与已获得技能** | `PlayerSelfInfo.marks` / `granted_skills` | 8.10.4（G-11 已落地，2.7 A 表） | `selfSeatInfo` 已含 `marks` / `grantedSkills` |
| F-60 | **距离与攻击范围指示** | `Query::distance` / `Query::attack_range`（`sgs_core` 已有，纯状态可算） | 8.11.2（G-16 已落地，2.7 A 表） | **身份局核心 UI，本期必做** |
| F-61 | **弃牌阶段手牌上限 · 需弃张数** | `ASK_DISCARD.min_choose` | 8.11.4（G-17 已落地，2.7 A 表） | 本期必做 |
| F-62 | **濒死求桃状态** | `RESPOND_TAO_*` + `dying_` | 8.11.5 | 本期必做 |
| F-63 | **AOE 群体结算进度队列** | `CardUseEvt.targets[]` + 依次 `EVT_ASK_ANSWERED` | 8.11.6 | 本期必做 |
| F-64 | **主公技代打提示** | `try_lord_call`（【激将】【护驾】） | 8.11.7（G-19 已落地，2.7 A 表） | 本期必做 |
| F-65 | **奖惩提示**（反贼死→摸3 / 主公杀忠→弃光） | `reason=punish` | 8.11.8 | 需进 `i18n.js` |
| F-66 | **主公座位金框标识** | `lord_seat` | 8.11.1（G-18 已落地，2.7 A 表） | `lordSeat` 已作为 `Q_PROPERTY` 暴露 |
| F-67 | **字体特效动画体系（FontFx）** | — | 3.7 | 用户明确要求：替代一切特效位图 |
| F-68 | **身份局对局界面四区布局规格**（菜单栏 / 中央 / 聊天 / 用户区，含 3–8 人座位算法与控件内部布局） | `GameClient` 已落地属性 + `SgsTheme` | 3.1 / 3.8.5 / 4.5.5 / 5.5 / 8.1–8.8 / 11.4 | 用户明确要求：所有区域按视口自适应，禁止写死尺寸 |
| F-69 | **主题包与页面级样式矩阵**（配色单一来源、运行时换肤、逐页背景色 / 控件色 / 样式明确规定） | `SgsTheme` + `resources/theme/` | — | 3.8.1 / 3.8.6 / 3.8.7；改配色只替换一个主题包文件，**零代码改动** |
| F-70 | **配音与音效体系**（BGM / UI 音效 / 出牌音效 / 武将台词，含插入点总表与资源兜底） | `SgsAudioProvider` + `resources/audio/` | — | 3.9 / 10.5；音频资源由用户提供，程序占位兜底 |
| F-71 | **用户资源兜底矩阵**（武将图 / 卡牌图 / 音频 / 主题包 / 字体，缺任一资源仍能跑完整一局） | `SgsArtProvider` + `SgsAudioProvider` + `SgsTheme` | — | 3.5 / 3.9.4 / A.5.1；按官方比例裁剪归一化，零资源可运行 |
| F-72 | **登录链有意偏离**：先选服务器 → 建连 → 登录 / 基于该服务器注册，账号按服务器隔离 | `connectToServer()` / `login()` / `loginOrRegister()` / `registerAccount()` | 4.5 / 5.1 / F-01、F-02 | 官方为先登录通行证再选大区；多群主各自部署故倒置 |
| F-73 | **官方两级信息架构**：首页模式选择 + 模式大厅 | `0x1040` / `roomList` / `selectedMode`（UI 本地态） | 4.3 / 4.5.3 / 6.1 | 禁止单页三栏仪表盘 |
| F-74 | **玩家资料页**（`ProfilePage`）：基本资料 / 战绩两分栏（**账号内容已全部移出**）；修改昵称、查资料 | `changeNickname()` / `queryProfile()` | 4.5.3 C / 5.3 / 11.3 | ★改密 / 切换服务器 / 退出登录 / 账号 ID 均已移出本页 → 统一在设置「账号安全」；改密后 token 吊销并重登 |
| F-75 | **官方国风构件全自绘**（牌匾 / 回纹金框 / 角花 / 印章 / 书法字 / 立体金朱砂按钮 / 水墨场景底） | `SgsTheme.*` + `qml/controls/InkScene.qml` | 3.8.8 / 3.8.6 | ★位图白名单不放宽，仍只允许武将图与卡牌图两类 |
| F-76 | **选将对话框**（`HeroPickDialog`，压在 `GamePage` 上的模态浮层）：非主公左右两列（主公已选武将 / 本人身份 / 候选卡 / 倒计时），主公单列（身份 → 候选 → 倒计时）；匹配完成即进入对局页，不再单独整页选将 | `currentAsk`（type=17 / `hero_candidates` / `timeout_ms` / `self_role` / `lord_seat` / `lord_hero_id` / `hero_pick_phase`）+ `heroPickDone` | 4.5.8 / 9.2 / 10.3.1 | ★普通场与 PVE 完全同一套 UI；`HeroPickPage` 仅作 `inGame=false` 兜底 |
| F-77 | **官方出牌指示线与出牌动画体系**（杀/闪/桃/无懈/濒死求桃/阵亡/判定/AOE/技能），全部 FontFx 自绘 | `EVT_*` + `CardUseEvt.targets[]` | 3.7 / 8.9 / 10.3.4 | 零位图 |
| F-78 | **桌面高 DPI 与移动端移植预留**（本期只做桌面端，不改实现计划） | `SgsTheme.dp()` + 逻辑像素口径 | 3.1 / 11.4.2 | 后期编译移动端时按预留约束扩展 |
| F-79 | **服务器列表 JSON 配置**（增 / 改 / 删双通道、IPv4 / 域名、单击服务器名即连接、版本校验门禁） | `servers.json` / `SgsServerConfig` | 1.4 / 4.5.1 / 5.1 / 5.2 | 启动读取、原子写、非法条目兜底 |
| F-80 | **首页入口按钮组**（画面中央大类入口 + 右侧竖排 4 枚玉牌功能列 + 左上个人中心 + 顶部公告横幅**与资料卡同排居顶**；大厅窄标题栏 + 带边框 tab 控件） | `modeInfo` / `announcements` | 6.1.1 | 全自绘、不放宽位图白名单；★2026-11-13 三次修订（用户定稿）：取消顶部标题栏、大类入口居中、功能按钮竖排贴右、音量并入设置、公告上移顶部；★第二轮：玉牌 5→4（删退出登录）、横幅与资料卡同一行、窄标题栏改图标按钮且横幅无外框 |
| F-81 | **中央处理区牌位生命周期**（入区 / 结算 / 响应并入 / 变暗 / 淡出进弃牌堆） | `eventPushed` 现有字段 + QML 本地 `StageModel` | 10.3.5 | 零 C++ / 零协议改动 |
| F-82 | **全站动画性能体系**（零资源、属性动画白名单、预算与禁用清单） | `SgsTheme.fx.*` / `FontFx` | 3.7 / 3.7.4 / 10.3.4 C | 8 人局 ≥55fps |

---

## 2. 契约补齐与 GUI 数据通道（最先实施）

本章定义 UI 依赖的 `GameClient` 契约与数据通道。G-01…G-19 在基线源码落地，C-01…C-06（含 D-01 双端 `AskStatePush` 契约）已在第 2 章落地，C-07…C-14 随第 6/7 章房间链与 PVE 链落地（2.7）；`GameClient` 与 `MockGameClient` 必须同契约，QML 才能零改动切换。

### 2.1 契约基线

| 能力 | 状态 | 源码依据 |
|---|---|---|
| `GameClient` 属性 / 信号 / `Q_INVOKABLE` 全量冻结清单 | ✅ 已具备 | `modules/game/include/game_client.h`（**`Q_PROPERTY` 31 项、信号 51 个、`Q_INVOKABLE` 41 个**；第 2 章补齐 `askTimeMsDefault` / `askState` 后的实测值） |
| 三个列表模型（座位 / 手牌 / 聊天）与通用模型 | ✅ 已具备 | `player_list_model.h` / `hand_cards_model.h` / `chat_list_model.h` / `variant_list_model.h` |
| `MockGameClient` 与 `GameClient` 同契约 | ✅ 已具备 | `mock_game_client.h`（逐项镜像，不继承、零网络） |
| 状态镜像四件套 | ✅ 已具备 | `sgs_apply_game_start/apply_event/apply_snapshot/apply_seat_state`（`game_client.cpp`） |
| 卡牌中文名/花色/点数补全 | ✅ 机制具备（依赖 card_db 已加载） | `HandCardsModel::normalize()` 调 `sgs::card_spec()` |
| 武将中文名/势力补全 | ✅ 机制具备（依赖 hero_db 已加载） | `PlayerListModel::normalize()` 调 `sgs::hero_def()` |
| 手牌可出高亮 | ✅ 已具备 | `setSelfHand()` 调 `sgs::Query::legal_cards()` 填 `playable` |
| 合法目标查询 | ✅ 已具备 | `queryLegalTargets(cardId)` / `isCardPlayable(cardId)` |
| 录像开关 | ✅ 已具备 | `recordEnabled` |
| Ask 倒计时数据源 | ✅ **G-01 已落地** | `game_client.cpp::onAsk` 读 field 9 `timeout_ms` |
| Ask 发起者 | ✅ **G-02 已落地** | `onAsk` 读 field 4 `actor_seat` → `currentAsk.actor` |
| Ask 超时通知 | ✅ **G-03 已落地** | `GameClient::onAskTimeout()` + `askTimedOut(quint64)` |
| 座位表随事件刷新 | ✅ **G-04 已落地** | `applyEvent()` 尾部 `refreshPlayersFromState()` / `refreshSelfSeatInfo()` / `playersUpdated` |
| 判定区字段 | ✅ **G-05 已落地** | `refreshPlayersFromState()` 填 `judgeArea` |
| 装备槽位结构 | ✅ **G-06 已落地** | `equipSlots` 恒长 5，含 `code/nameCn/range` |
| GUI 进程加载卡牌/武将库 | ✅ **G-07 已落地** | `apps/sgs_qt/main.cpp::loadGameDataOrWarn()` 在 QML 建树前调 `loadGameData()` |
| QML 可调的人机/模式/公告/排行/托管入口 | ✅ **G-08 已落地** | `game_client.h` 全部 `Q_INVOKABLE` |
| `CHOOSE_OPTIONS` 选项下发 | ✅ **G-09 已落地** | `session.cpp::issue_ask` 遍历 `option_ids`；`codec/game.cpp` 写 field 3/7/8 |

### 2.2 契约补齐清单

> 编号 `G-xx`。★**G-01…G-19 均已在基线源码落地**（2.7 A 表逐项给出源码落点）；本节各条给出契约项的字段、消息号与最终实现形态，供 QML 绑定与 `MockGameClient` 镜像使用；「契约背景」描述该契约项所解决的技术问题，不代表当前实现状态，「实现形态」即基线最终代码。补齐一律遵循 **只新增、不删除、不改语义**（SemVer MINOR），且 **`GameClient` 与 `MockGameClient` 必须同步改**（否则 Mock 与真实实现分叉，第 4 章的"QML 零改动切换"失效）。

#### G-01　`currentAsk` 超时时长 `timeout_ms`（F-31）

- **契约背景**：`onAsk()` 解析 `AskPush` 时读了 1/2/3/5/7/8/10/11/12/13 号字段，**未读 field9 `timeout_ms`**（`modules/game/src/game_client.cpp::onAsk`），`currentAsk` 里没有 `timeout_ms` 键。
- **源码依据**：`sgs_game.proto` `AskPush{9=timeout_ms}`；服务端 `issue_ask()` 已在 `codec::AskPush::timeout_ms` 填值（含逃跑/托管加速收缩逻辑）。
- **实现形态**：`onAsk()` 增 `m["timeout_ms"]`（`fld_i64(p, 9, &v)`，缺省回落 `15000`）。`MockGameClient` 假 Ask 同步带该键。
- **UI 侧约束**：倒计时一律用 **单调钟**（`QElapsedTimer` / `Timer` 累加 ms）驱动，**禁止**用 `QDateTime::currentDateTime()` 差值（2.5 第 6 条：超时判定禁 wall clock）。

#### G-02　`currentAsk` 发起者 `actor`

- **契约背景**：`onAsk()` 未读 field4 `actor_seat`。
- **实现形态**：增 `m["actor"]`（`int`，缺省 `-1`）。UI 在 `RESPOND_*` / `USE_SKILL` 面板上显示"由 X 号位发起"。

#### G-03　Ask 超时通知 `askTimedOut`（F-40）

- **契约背景**：`onMessage()` 中 `case kMsgAskTimeout: break;`（注释"超时由服务端代答"）——服务端确实会代答，但**客户端不知道本次 Ask 已结束**，`currentAsk` 不会被清空，面板继续可点，玩家点了会回 `10021`（seq 不匹配）。
- **源码依据**：`game_client.cpp` 消息分发表；`AskTimeoutPush{1=seq 2=ask_seq 3=default_answer}`（`sgs_game.proto`）。
- **实现形态**：实现 `onAskTimeout()`：① 若 `ask_seq == currentAsk_.seq` 则清空 `currentAsk_`；② 新增信号 `askTimedOut(quint64 askSeq)`（新增信号，不删不改既有信号）。
- **UI 侧约束**：收到该信号后面板整体置禁用 + 显示"已超时，系统代答"，**禁止**继续提交。

#### G-04　座位表随 `EventPush` 刷新（F-24/F-25/F-33）

- **契约背景**：`refreshPlayersFromState()` 只在 `applyStart` / `applySnapshot` / `applySeatState` 三处调用；**`applyEvent()` 内没有调用**——`state_->apply_event(e)` 更新了镜像态，但 `playersModel_` 未同步，于是伤害、装备、横置翻面、阵亡、身份亮明等事件在座位表上**完全不刷新**。
- **源码依据**：`game_client.cpp` 中 `refreshPlayersFromState` 的 4 处出现（定义 1 处 + 调用 3 处），调用点均不在 `applyEvent` 内。
- **实现形态**：`applyEvent()` 在 `state_->apply_event(e)` 与手牌镜像维护之后、`emit eventPushed(em)` 之前，调用 `refreshPlayersFromState()` + `refreshSelfSeatInfo()` + `emit playersUpdated()`。
- **红线**：模型刷新**不触碰** `state_`，故对 `fingerprint64()` 与录像 `state_fp` 对拍**零影响**（fp 只由 `GameState` 决定）；但必须在人工审查中确认这一点（见 V2-6）。
- **性能**：8 座位全量重建，事件峰值每秒数条，开销可忽略；仍要求用 `setPlayers()`（内部 `beginResetModel/endResetModel`）而非逐格 `dataChanged`，避免 QML 端闪烁。

#### G-05　座位行判定区 `judgeArea`（F-28）

- **契约背景**：`refreshPlayersFromState()` 组装的行字段里**没有** `judgeArea`；而 `sgs::PlayerPublicInfo::judge_area` 与协议 `PlayerPublicInfo.judge_area`（field 20）都已存在并下发，只是没进模型。
- **实现形态**：增 `judgeArea`（`QVariantList`，元素 = `{rawId, code, nameCn, type, suit, rank}`（6 键，由 `card_spec` 补全；`suit`/`rank` 供判定区牌花色点数展示）。`PlayerListModel::Roles` 增 `JudgeAreaRole`；`normalize()` 不参与判定区（保持纯展示补全）。

#### G-06　装备区分槽 `equipSlots`（F-27）

- **契约背景**：`refreshPlayersFromState()` 把 5 个 `equip_slots` 展平成一个 `equips` 列表（`QVariantList` of rawId），UI 无法知道哪张是武器、哪张是 −1 马。
- **实现形态**：**保留** `equips`（兼容既有消费方），**新增** `equipSlots`：`QVariantList` **长度恒 5**，下标按 `sgs::EquipSlot`（`WEAPON=0/ARMOR=1/HORSE_MINUS=2/HORSE_PLUS=3/TREASURE=4`）。
  - 每槽元素为**单张** `QVariantMap{rawId, code, nameCn, type, range}`；**空槽为空 `QVariantMap`**（QML 判 `Object.keys(slot).length === 0`）。
  - ★**落地口径修正**：原设计拆成 `equipSlots`（rawId 列表）+ `equipSlotsInfo`（详情）两个平行数组；实际用一个对象数组即可完整表达，且避免两处平行结构易分叉，**已合并**。
- **UI 侧约束**：装备区一律按 5 槽位渲染（空槽画占位框），**禁止**按 `equips.length` 动态排版（否则装备数量变化会导致布局跳动）。

#### G-07　GUI 进程加载卡牌库 / 武将库（F-25/F-29）

- **契约背景**：`load_hero_db()` / `load_card_db()` / `init_game_data()` **只在 `apps/sgs_headless/main.cpp` 里调用**；`apps/sgs_qt/main.cpp` 只有 `QGuiApplication` + 暴露 `GameClient` + 加载 QML，无任何数据加载。结果：`HandCardsModel::normalize()` 里 `card_spec()` 返回 `nullptr`，`nameCn/suit/rank/type/code` 全空；`PlayerListModel::normalize()` 里 `hero_def()` 返回 `nullptr`，`heroName/kingdom` 为空。
- **源码依据**：`sgs_headless/main.cpp::loadGameData()`（含 `findDataFile` 的七级查找顺序：环境变量 → 编译期路径 → 可执行文件周边 → 当前目录）；`sgs_qt/main.cpp` 无对应代码。
- **实现形态**：`modules/game` 提供**自由函数** `bool sgs_load_game_data(const QString& dataDir, QString* err)` 与 `QString sgs_find_data_file(...)`（QtCore only，内部调 `load_card_db/load_hero_db/load_skill_db/init_game_data`）；`GameClient::loadGameData(dataDir, err)` 包一层（额外载 G-13 卡牌描述并置 `gameDataReady`）。
  - `sgs_headless` 与 `sgs_qt` 两个 `main()` **共用同一份实现**（无头端原自带的 `findDataFile/loadCardDb` 已删除），查找顺序唯一：显式目录 → 单文件环境变量（`SGS_CARD_DB`/`SGS_HERO_DB`）→ 编译期路径宏 → `SGS_DATA_DIR` → 可执行文件周边 → 当前目录周边。
  - 缺失时 GUI 必须给出明确 `qCritical` 提示并**允许继续运行**（降级为占位显示），不得静默空白或崩溃。
- **红线**：`sgs_core` 零 I/O 红线不变——读文件仍在 app/业务层，`sgs_core` 只接收 JSON 文本。

#### G-08　入口方法的 `Q_INVOKABLE` 暴露（F-07/F-20/F-21/F-13/F-32）

- **契约背景**：下列方法在 `game_client.h` 中声明为**普通 public 成员函数**，没有 `Q_INVOKABLE`，QML 无法通过元对象系统调用：

  | 方法 | 影响的 UI 功能 | 影响的消息 |
  |---|---|---|
  | `getModeInfo()` | F-07 首页模式列表 | 0x1040 |
  | `listAnnouncements()`（已有 `Q_INVOKABLE` 包装 `refreshAnnouncements()`） | F-12/F-47 | 0x1020 |
  | `createPveSession(...)` / `leavePveSession()` | F-20/F-21 人机对战 | 0x1050/0x1052 |
  | `queryLeaderboard(etag)`（已有 `Q_INVOKABLE` 包装 `refreshLeaderboard()`） | F-13/F-46 | 0x1060 |
  | `setTrustee(bool)`（已有 `Q_INVOKABLE` 包装 `requestToggleTrustee()`） | F-32 托管 | 0x1204 |
  | `debugEndGame()` / `devPing()` | 调试页（仅 `debug_tools`） | 0x104A/0x14FF |

- **实现形态**：对上述**尚无 `Q_INVOKABLE` 包装**的（`getModeInfo`、`createPveSession`、`leavePveSession`、`debugEndGame`、`devPing`）补 `Q_INVOKABLE`。★`createPveSession` 的 `quint64 dbgSeed` 参数在 QML 侧传 JS number 可被自动转换，但**必须给默认值**，避免 QML 少传参导致调用失败。
- **纪律**：新增方法一律 `Q_INVOKABLE`，且 `MockGameClient` 同签名补齐。

#### G-09　`CHOOSE_OPTIONS` 选项编号与标签下发（F-35/F-39，跨端字段）

- **契约字段**：
  1. 协议层：`AskOption` 的 `oneof opt` 里有 `option_id = 3`（`sgs_game.proto`）；
  2. 服务端结构体层：`src/codec/game.hpp::AskOption` **只有** `has_card/card/has_target/target_seat/viewas_skill/group_id`，**没有 `option_id` 字段**；
  3. 编码层：`encode_ask_push()` 只写 1/2/5/6 四个子字段，**从不写 field3 `option_id`**；
  4. 构造层：`GameSession::issue_ask()` 只把 `option_cards` 与 `option_targets` 塞进 `a.options`，**从不处理 `ctx.option_ids` / `ctx.option_labels`**。
- **UI 约束**：`ASK_CHOOSE_OPTIONS`（如【耀武】二选一、【反间】猜花色、【刚烈】弃牌或受伤、【寒冰剑】）下发时 `options` 为空数组，UI 拿不到任何可选项，玩家无法操作（无头端靠 `AutoPlayDriver` 取首项 + 服务端兜底代答才没暴露）。
- **实现形态**：
  - `src/codec/game.hpp::AskOption` 增 `bool has_option_id = false; int32_t option_id = 0; std::string option_label;`
  - `encode_ask_push()` 增写 `field3 = option_id`、`field7 = option_label`（新字段号，**向后兼容**，旧客户端忽略）
  - `issue_ask()` 增：遍历 `pa.ctx.option_ids` 生成 `AskOption{has_option_id=true, option_id=i}`；`option_label` 取自 `pa.ctx.option_labels`（`sgs/ask.h::AskContext::option_labels`，S5.4b 已加但**从未下发**）
  - 客户端 `onAsk()` 增读 `field3 → options[].option_id`、`field7 → options[].option_label`
  - `SGS_PROTOCOL_VERSION` 按总体方案书 4.1 递增 MINOR（字段增加 = MINOR）；`sgs_game.proto` 同步增字段号注释
- **UI 侧强制约束**：即使补齐，UI 仍必须实现 **"options 为空"降级**——`GenericAskPanel` 在 `options` 为空时显示"请稍候/系统代答中"而不是崩溃或空白（对应未知 `ask_type` 与历史录像回放场景）。
- **影响面（实测枚举，共 5 处填充点）**：`sgs_core` 中有 5 处技能/武器填充了 `option_ids`+`option_labels`，全部落在 G-09 影响范围内——【华雄·耀武】`{recover,draw}`、【夏侯敦·刚烈】`ids/labels`、【周瑜·反间】`{spade,heart,club,diamond}`、【诸葛亮·观星】`{to_top,to_bottom}`、`cards/standard/weapon.cpp`（寒冰剑类）`{discard_one,source_draw_one}`。**G-09 不补齐 = 这 5 个技能在 GUI 下全部不可操作。**

#### G-10　`USE_SKILL` 技能列表下发（跨端字段，预留）

- **契约字段**：
  1. `sgs/ask.h::AskContext` 有 `option_skill_ids`（USE_SKILL 专用：可选主动技 id 列表）；
  2. 服务端 `issue_ask()` 只遍历 `option_cards` 与 `option_targets`，**从不遍历 `option_skill_ids`**；
  3. `codec::AskOption` 与协议 `AskOption` 都**没有 skill_id 字段**，编码层无从下发。
- **约束**：经全仓检索，`sgs_core` 中 **`AskType::USE_SKILL` 的产生点为 0**——当前标准包的主动技（【仁德】【制衡】【苦肉】【青囊】等）走的是 **`YES_NO`（"是否发动【X】"）+ 二次询问**，而非 `USE_SKILL`。故本项为**预留能力缺口**，不阻塞当前 27 将的对局。
- **实现形态**：`AskOption` 增 `string skill_id = 8`；`issue_ask()` 增遍历 `option_skill_ids`；客户端 `onAsk()` 增读。
- **UI 侧强制约束**：`SkillPanel` 必须按"`options` 中带 `skill_id` 的条目"渲染；**`options` 为空时不得渲染空面板**，降级为 `GenericAskPanel` 的"请稍候"。

#### G-11　自己的"技能标记 / 已获得技能"进入 `selfSeatInfo`

- **契约背景**：协议 `PlayerSelfInfo{4=marks 5=granted_skills}` 已下发；客户端 `apply_start/apply_snapshot` 已把两者写入 `state_`（`PlayerState::marks` / `granted_skills`）；但 **`GameClient::refreshSelfSeatInfo()`（game_client.cpp:1211）只组装了 seat/playerId/nickname/heroId/hp/maxHp/role/alive/handCount**，两个字段均未进入 `selfSeatInfo_` → QML 拿不到。
- **实现形态**：`refreshSelfSeatInfo()` 增 `marks`（`QVariantMap{标记名: 层数}`，协议只下发键名、层数本地恒 0）与 `grantedSkills`（`QVariantList[{id, name}]`，`name` 由 `sgs::skill_rows()` 对账表补全中文，查不到回落 id）。
- **UI 侧约束**：标记以"技能标记"小图标 + 数量渲染（`MARK_CHANGE` 事件驱动增减动画）；获得的技能并入技能列表区展示，**不改变**武将原有技能区的顺序。

#### G-12　武将技能查询接口 `heroInfo` / `heroSkills`

- **契约背景**：`sgs/hero_db.h` 的 `HeroDef` 已含完整展示所需字段（见下），且 `heroes_standard.json` 中每个武将都带 `skill_defs[]`（`id/name/class{ normal | lord }/locked/desc` —— **desc 是官方中文完整描述**）；但 `GameClient` **没有任何向 QML 暴露武将/技能详情的方法**。
- **数据源（均已随 `sgs_core` 同步到客户端，零新增依赖）**：

  | 字段 | 来源 | 用途 |
  |---|---|---|
  | 武将中文名 / 势力 / 性别 / 体力上限 / 是否主公将 | `sgs::hero_def(id)` → `HeroDef{name,kingdom,male,max_hp,lord}` | 武将框、选将卡 |
  | 技能列表（id / 中文名 / 锁定技 / 主公技 / 描述） | `HeroDef::skills` → `HeroSkillDef{id,name,locked,lord,desc}` | 技能区、tooltip |
  | 技能中文名与分类（对账用） | `sgs::skill_rows()` → `SkillRow{hero_id,skill_id,skill_cn,kind}` | 同上（C++ 注册与 JSON 双源，取 JSON 为准） |
  | 主公候选池 | `sgs::lord_hero_ids()` | 选将页"主公"标识 |

- **实现形态**：`modules/game` 新增 `Q_INVOKABLE` 查询（**只做查表与补全，不做任何规则判断**）：
  - `QVariantMap heroInfo(const QString& heroId)` → `{id,name,kingdom,kingdomName,male,maxHp,lord}`（`kingdomName` 未知势力回落 `?`，见 8.2.1 / V8-13）
  - `QVariantList heroSkills(const QString& heroId)` → `[{id,name,locked,lord,desc,kind}]`（`kind` 取自 `sgs::skill_rows()`，查不到按 `lord/locked` 推导）
- **红线**：这些方法**只读 `hero_db` / `skill_db`**，不得调用 `Engine`、不得做合法性推演；`MockGameClient` 同签名补齐（直接返回同一份静态数据即可，因为纯查表）。

#### G-13　卡牌中文描述数据源 `cards_desc_identity.json`

- **契约背景**：插件 `config/cards_desc_identity.json`（32 张卡的官方中文完整描述，含装备技能、攻击范围等）位于 **插件 `config/` 目录**，而 `tools/sync_sgs_core.sh` 只同步 `sgs_core/` 子树 → **客户端副本里没有这份数据**（已核对：客户端 `sgs_core/data/` 只有 `cards_standard.json` / `heroes_standard.json` / 两个 AI 配置）。
- **实现形态**：把 `cards_desc_identity.json` **移入插件 `sgs_core/data/`**，随 `tools/sync_sgs_core.sh` 单向进入客户端 `sgs_core/data/`（单一权威源，与 2.4 ④ 一致，无双份维护）。
  - ★迁移后必须同步修正服务端 `config_loader` 的读取路径，否则**服务端自身加载失败**——列为迁移的强制检查项。
  - 加载时机与 `heroes_standard.json` 同批（G-07 的 `sgs_load_game_data()` 内）。
- **UI 侧约束**：tooltip 文本缺失时**显示牌名 + 花色点数即可，不得弹空白框或报错**。

#### G-14　手牌模型武器 `range`

- **契约背景**：`sgs::CardSpec::range`（武器攻击范围，`sgs/card.h`）在 `CardSpec` 中存在，但 `HandCardsModel::normalize()`（hand_cards_model.cpp:44-68）只填了 `suit/rank/type/name/nameCn/code`，**未填 `range`**；装备区同样拿不到。
- **实现形态**：`normalize()` 增 `range`；`equipSlots[]` 每槽已带 `range`（G-06 定稿：原 `equipSlotsInfo` 平行数组已合并，代码中无此键）。
- **UI 侧约束**：仅武器槽（`EquipSlot::WEAPON`）显示范围数字；`range==0` 视为无效值，不显示。

#### G-15　PVE 会话结束结果 `pveResult`

- **契约背景**：协议 `SessionEndEvt{1=session_id 2=result}`，但 `onPveEventPush()`（game_client.cpp:1779）的 `code==2` 分支只置 `inGame_=false`，**未读 field2 `result`**。
- **实现形态**：解析并写入 `sessionId_` 伴随的 `lastPveResult_`，供结算页在 `GameOverPush` 之前先给出会话级提示。
- **降级**：PVE 打完仍会收到 `GameOverPush`（0x1106），结算数据以 `GameOverPush` 为准，`result` 仅作补充。

#### G-16　距离与攻击范围只读查询

- **契约背景**：`sgs_core` 已提供纯状态只读接口 `Query::distance(from,to)`（`query.cpp:30`，环座最小步数 + 有向坐骑修正：−1 马=我算别人 −1，+1 马=别人算我 +1）与 `Query::attack_range(seat)`（`query.cpp:55`，默认 1，装备武器时取 `CardSpec::range`）。二者**均不需要 `Engine`**（构造 `Query(st, nullptr)` 即可，`rule_mod_sum` 传 `ctx=nullptr` 视为条件恒生效），客户端完全可用。
- **但**：`GameClient` **只暴露了** `queryLegalCards / queryLegalTargets / isCardPlayable`，**没有** `distance` / `attackRange`。
- **UI 需求**：三国杀身份局的决策核心就是"我能不能打到他"——玩家看到自己装了【青龙偃月刀】（range 3）、对方座位隔了 2 个位、有没有 +1 马，才能判断哪些目标可打、哪些不可打。只给"可点/不可点"的高亮**不足以让玩家学会规则**，官方 UI 也始终显式展示距离与范围。
- **实现形态**：`GameClient` 增三个 `Q_INVOKABLE`（只转发 `sgs::Query`，**不做任何规则实现**）：
  - `int distanceTo(int fromSeat, int toSeat)`
  - `int attackRangeOf(int seat)`
  - `int handLimitOf(int seat)`　——★见 G-17
- **红线**：这三个方法**必须是 `sgs::Query` 的薄封装**，不得在客户端重写距离算法（重写必与服务端分叉，正是 fp 校验要对拍的东西）。
- **Mock 同步**：`MockGameClient` 同签名返回基于 Mock 状态的真实计算值。

#### G-17　手牌上限只读查询

- **契约背景**：引擎 `run_phase_discard()`（`engine.cpp:1370`）以 `limit = api_hand_limit(seat)` 计算上限，`over = hand.size() - limit`，然后 `min_choose = max_choose = over`。**`limit` 本身不下发**，只下发 `over`。
- **影响**：UI 只能从 `min_choose` 反推出 `limit = handCount - min_choose`（纯算术，可接受），但**没有权威来源**；且 HAND_LIMIT 类 RuleMod（如【妄尊】令主公上限 −1）生效时，玩家看到"要弃 3 张"却不知道上限变成了多少。
- **实现形态**：`handLimitOf(seat)` 由 `mySeat` 的 `hp` 为基础（客户端镜像态有 `hp`），叠加**当前 Ask 反推**——即 `handCount - currentAsk.min_choose`（仅 `ASK_DISCARD` 且 `decider==mySeat` 时有效）；其余情况返回 `hp`（标准规则默认）。
- **UI 侧约束**：显示"手牌上限 N · 需弃 M 张"，**N 的来源必须标注为推导值**；服务端若后续下发权威上限则改为直读（契约只增不改）。

#### G-18　主公座位号 `lordSeat` 属性

- **契约背景**：`GameClient` 有成员 `lordSeat_`（`game_client.h:342`）且 `PlayerListModel` 已据此填 `isLord` 行字段，**但没有 `Q_PROPERTY` 暴露 `lordSeat`**。
- **影响**：结算页、主公技提示、开局"主公是 X 号位"播报都要用到座位号，只能遍历模型找 `isLord==true`。
- **实现形态**：增 `Q_PROPERTY(int lordSeat READ lordSeat NOTIFY gameStateChanged)`（**只增不改**）。

#### G-19　主公技"代打"询问中文文案模板

- **契约背景**：`Engine::try_lord_call()`（`engine.cpp:866`）在响应窗口前逐个询问同势力角色，走 **`YES_NO`**，其 `prompt` 为主公技技能 id（`jijiang` / `hujia`）。UI 必须显示"**是否为主公（X 号位）代为使用【杀】**"这类完整句子，光有 `jijiang` 不够。
- **实现形态**：`i18n.js` 的 `promptMap` 登记 `jijiang` / `hujia` **两条完整中文句子**（含 `{actor}` 占位），`SgsText.askPrompt()` 用 `currentAsk.actor + 1` 填出主公座位号；不使用 `{skill}` / `{skillCn}` 通用模板机制。
- **验收**：装备【八卦阵】与主公技场景必须出现完整中文句子，不得只显示技能 id。

#### G-20　选将期 UI 承载方案（零新增契约）

- **源码时序（服务端插件 + 客户端逐层核对，决定 UI 形态）**：

  | 步骤 | 源码 | 下发内容 |
  |---|---|---|
  | ① 随机身份 | `sgs_core/src/engine.cpp:220` `rules_->assign_roles(d, rng_)` | 主公 `role_revealed=true`；**此时不下发** |
  | ② 候选池 | `engine.cpp:228` `setup_hero_selection()` | 主公 = 主公技武将 + 随机 2 名；其余 3 选 1；字典序 |
  | ③ 进入选将期（★2026-11-24 官方流程） | `engine.cpp` `hero_pick_lord_first_` | **只有主公**先 `push_ask(HERO_PICK)`；其余座位进 `hero_pick_pending_` 待命（`hero_pick_all_open_=false`）；`started_=false`，**不发牌、不进入回合** |
  | ④ 真人收到 Ask | `src/game/session.cpp` HERO_PICK 分流 → `issue_ask()` | `AskPush` 带 `hero_candidates`(13)、`self_role`(14)、`lord_seat`(15)、`lord_hero_id`(16)、`hero_pick_phase`(17)：`phase=1` 主公选将（`lord_hero_id` 空）/ `phase=2` 其余玩家（带主公已选） |
  | ⑤ 主公应答 → 其余开选 | `sgs_core/src/engine.cpp` `inject_hero_pick()` | 主公应答后 `hero_pick_all_open_=true`，对 `hero_pick_pending_` 每个座位 `issue_hero_pick_ask()`；AI 座位由 `tick_hero_pick()` 自动选将，**不发网络 Ask** |
  | ⑥ 全员选完 | `session.cpp` → `on_all_hero_picked()`；`engine.cpp` | `fire_game_start("after_heroes"/"before_deal"/"game_start")` → 发牌 + 首回合 |
  | ⑦ **GameStartPush（提前）** | `session.cpp` `GameSession::start()` 在 `step_loop()` 前调 `send_game_start_push()` | 选将开始前即下发 `lord_seat` / `seat_count` / `public_info[]` / `self`（含 `self_role`；此时 `hero_id` 为空）；`GameStart` 事件时补发 `SeatStatePush` 亮出全员武将 |
  | ⑧ 客户端进入对局态 | `game_client.cpp` `applyStart()` | **`inGame_=true` 在选将前**；`players` / `selfSeatInfo` / `mySeat` / `lordSeat` 由提前的 `GameStartPush` 初始化；`heroPickDone` 由 `GameStart` 事件置位 |

- **选将期契约**：不新增消息号、不递增协议 MINOR；仅在 `AskPush` **追加字段号 14–17**（proto 字段号可增，协议版本仍为 1.2）：
  - `currentAsk.type === 17` → `route.js` 先判 `inGame`（提前的 `GameStartPush` 已置位）→ 进入 `GamePage`；选将作为页内 `HeroPickDialog` 模态浮层；`heroPickDone`（`GameStart` 事件）收口浮层并触发身份提示。
  - 非主公 Ask 必带 `lord_hero_id`（主公已选武将），对话框左列展示「主公已选择 + 武将图」；主公 Ask `hero_pick_phase=1` 且 `lord_hero_id` 为空，对话框改单列。
  - 身份提示在对话框内直接显示（`self_role` / `selfSeatInfo.role`），**不得**等对局开始后再提示。
  - `MockGameClient` 造一条 `currentAsk{type:17, hero_candidates, timeout_ms, self_role, lord_seat, lord_hero_id, hero_pick_phase}` 即可跑通两种布局，零新增属性/信号。
- **与官方一致**：主公先选 → 主公应答后其余玩家同时选 → 全员选完同时亮将 → 正式开战。AI 座位由服务端自动选将，UI 只显等待/已选，不画可点控件。
- **降级**：`GameStartPush` 缺失（旧服务端）时 `route.js` 仍以 `heroPicking` 兜底到 `HeroPickPage`；座位数取 `roomInfo.seat_count` / PVE 本地入参 / 兜底 `8`，**不得白屏、不得回房间页**。
- **影响面**：`HeroPickDialog`（`qml/components/`）为唯一选将对话框；`HeroPickPage` 保留为 `inGame=false` 兜底宿主；`HeroPickPanel` 复用第 9 章候选卡组件。

### 2.3 GUI 数据通道与资源打包

1. **数据文件**：`sgs_core/data/{cards_standard.json, heroes_standard.json, cards_desc_identity.json, ai_cooperation.json, ai_weights.json}` 由 CMake **安装期 `install()`** 落盘到**安装根 `share/sanguosha/data/`**（完整目录树与文件清单见总体方案书 2.6.5；或在开发期直接按 `findDataFile` 的查找顺序命中源码树路径），**不重复入库、不就地修改副本**（总体方案书 2.4 ④ 同步规则）。`install()` 只用相对 `DESTINATION`，安装根由命令行 `--prefix` 决定，禁止写死。
2. **加载时机**：`QGuiApplication` 构造后、加载 QML 前（见 G-07）。
3. **资源打包**：`qt5_add_resources` 两个 qrc（`qml/qml.qrc` prefix `/qml`、`resources/resources.qrc` prefix **`/art` `/audio` `/theme` `/fonts` `/data`**，与 1.4 目录树一致）。★**保留**既有 `qml/main.qml` 路径与 prefix——S9 静态检查项 `S9-G02` 依赖该路径存在。
4. **★基线配置不进 qrc**：源码树 `resources/config/servers.json` 是**唯一出厂分发源**（出厂 1 条本地默认服务器），必须留在真实文件系统；`SgsServerConfig`（QtCore only，`QJsonDocument` + `QSaveFile`）在 `QGuiApplication` 构造后、加载 QML 前按 1.4 四级顺序读入并通过 `qmlRegisterSingletonType` 暴露给 `ServerSelectPage`。运行时用户态增改删写 `QStandardPaths::AppConfigLocation`（或 `SGS_CONFIG_DIR`），**绝不写源码树与安装根 `config/`**（总体方案书 2.6.5）。`qrc` 只读，放进去就无法用 UI 写回；`QSettings` 只存 UI 偏好，不存服务器条目。
5. **★本章与第 3/4 章的分工**：第 1 条（五个规则 JSON 的 `install()` 落盘到安装根 `share/sanguosha/data/`）与第 2 条（数据加载时机）在第 2 章完成；第 3 条（两个 qrc）与第 4 条（`SgsServerConfig` / `servers.json` / `mode_ui.json`）依赖 `SgsTheme` / `SgsArtProvider` 单例与 `main.qml` 路由，由第 3/4 章建立，并随第 4 章按总体方案书 2.6.1 阶段五完成 Release 安装、按 2.6.5 核对运行时布局。★**第 2 章不新增 QML 页面**，`qml/main.qml` 保持 S9 占位（2.7 A 表），因此 2.6 表中依赖页面控件的验收项在本章只判契约侧，界面实调按 1.5.1 归后续章节。

### 2.4 契约变更纪律

1. **只增不改**：`game_client.h` 的既有属性名/信号名/方法签名**禁止删除或改语义**；新增一律追加（12.4.1 SemVer 约定）。
2. **双实现同步**：任何对 `GameClient` 契约的增改，必须同 PR 内同步 `MockGameClient`，并由第 14 章的契约一致性脚本断言。
3. **业务下沉禁止**：新增字段一律由 `modules/game` 计算填充；QML 侧**不得**为了显示而自行推导规则（如"根据 hp 和 max_hp 判断是否濒死"这类可接受的纯展示判断除外，涉及合法性/结算的一律禁止）。
4. **协议改动走 MINOR 递增 + 双端同步**：G-09/G-10 属协议加法，必须同步改 proto 注释、版本宏、客户端解码、Mock 数据。

### 2.5 文案与本地化层（影响所有面板）

**约束**：服务端下发给人看的文本**不是中文**，而是英文内部 key。若直接把 `prompt` 绑到界面文本，玩家会在出牌阶段看到 `play_phase` 这样的字符串。

**文案键全集（源码枚举）**：

| 来源字段 | 实际取值（英文 key） | 出现处 |
|---|---|---|
| `AskPush.prompt` | `play_phase` / `discard_phase` / `dying_peach` / `pick_hero` / `respond` / `card_second` / `duel` / `wuxie` / `wugu` | `engine.cpp` 与各技能文件 |
| `AskPush.prompt`（技能名） | `guohe` `shunshou` `jiedao` `zhiheng` `rende` `lijian` `guicai` `guanxing` `ganglie` `yaowu` `fankui` `tuxi` `jieyin` `qingnang` `liuli` `cixiong` `qinglong` `yiji` `fanjian` `fanjian_target`　＋主公技 `jijiang` `hujia`（G-19，含 `{actor}` 占位） | 各 `heroes/standard/*.cpp` / `qml/js/i18n.js` |
| `AskContext.option_labels` | **实测全集 12 个**：`recover` `draw` `spade` `heart` `club` `diamond` `to_top` `to_bottom` `discard_one` `source_draw_one`　＋【刚烈】`discard2` `damage1` | `huaxiong.cpp` / `xiahoudun.cpp` / `zhouyu.cpp` / `zhugeliang.cpp` / `weapon.cpp`；★`xiahoudun.cpp` 用**局部 `labels` 向量 + `push_back`** 组装，与其余四处的初始化列表形态不同，静态差集脚本必须两种形态都扫 |
| `CardMoveEvt.reason` / `DamageEvt.reason` 等 | **实测全集 45 个**（另 1 个 `evt` 是空 `reason` 兜底 `msg_id`，登记在下行 `msgIdMap`，不计入本表）：`draw` `discard` `steal` `gain` `give` `equip_replace` `reshuffle` `draw_empty` `judge_replace` `delayed_enter` `delayed_flow` `delayed_resolved` `skip_phase` `reorder_top` `reorder_bottom` `turn_start` `turn_end` `round_start` `damage` `punish` `death` `game_start` `after_heroes` `before_deal` `extra_sha` `biyue`　＋伤害来源类 `sha` `juedou` `nanman` `wanjian` `shandian` `fanjian` `ganglie`　＋技能/装备类 `bagua` `cixiong` `guanshi` `hanbing` `qinglong` `zhugelian` `liuli` `rende` `tuxi` `wuxie` `wugu` `taoyuan` | `engine.cpp` / 各技能与卡牌文件 |
| ★`punish`（奖惩专用） | 主公杀死忠臣 → 主公弃置所有手牌与装备（`engine.cpp:1005`）；UI 文案映射为「弃置所有牌（惩罚）」 | `engine.cpp` |
| `MessageEvt.msg_id`（`EVT_MESSAGE` 事件 20 / 系统播报） | **实测全集 18 个**：`round_start` `turn_start` `turn_before` `turn_after` `turn_end` `game_start` `skip_phase` `draw` `reshuffle` `judge_replace` `delayed_enter` `delayed_flow` `equip_replace` `gain` `steal` `wugu` `liuli`　＋`evt`（`session.cpp::encode_event_payload` 在 `e.reason` 为空时下发的兜底 `msg_id`，真实可达界面，必须登记）；其中 `round_start` 的 `value` 是权威轮次（8.11.9），`turn_start`/`turn_end` 驱动回合横幅（8.6.1） | `engine.cpp` / `session.cpp` |

**落地方案（强制）**：

1. **单一映射文件**：`apps/sgs_qt/qml/js/i18n.js`（纯 JS 对象，**不是规则逻辑**，不违反解耦红线），承载 `promptMap` / `optionLabelMap` / `reasonMap` / `msgIdMap` 四张表（`msgIdMap` 与 `reasonMap` 分表，见第 5 条）。
2. **统一入口**：`SgsText.text(key)` / `SgsText.askPrompt(ask)` / `SgsText.optionLabel(key)`；**QML 任何位置禁止直接把 `currentAsk.prompt` 绑到 `Text.text`**。
3. **未登记 key 的降级**：显示**服务端原文**（便于排查）+ 调试模式下角标提示"未登记文案"，**禁止**显示空串或崩溃。
4. **模板变量**：部分 prompt 需携带座位/牌名（如"是否对 3 号位使用【杀】"），映射值支持 `{seat}` / `{card}` 占位，由调用方传入后替换；**不得**在 i18n 里做规则判断。
5. **契约表同步纪律**：服务端每新增一个 prompt / option_label / `msg_id` / `reason`，`i18n.js` 必须同 PR 登记；第 14 章 L1 静态检查 `tests/check_i18n_keys.py`（由 `tests/check_s10_ch2.py` 复用调用）——**枚举服务端源码中的全部 prompt / option_label / `msg_id` / reason 字面量，与 `i18n.js` 的键集合求差集，差集非空即 FAIL**。★`msg_id` 单独一张 `msgIdMap`，不与 `reasonMap` 混表（同名 key 语义不同：`round_start` 是系统播报，`reason` 是移动原因）；**V2-18 必须对 `msgIdMap` 单独求差集**，不得拿混表假通过。★**第 2 章已落地**：`i18n.js` 具备 `promptMap` / `optionLabelMap` / `reasonMap` / `msgIdMap` 四张表并提供 `msgText(key)` 独立入口；`decode_event` case 20 已全放行（C-02/C-05），`em` 带 `msgId` / `args`，仅 `round_start` 把 `args[0]` 转 `evt.value`；`optionLabelMap` 补齐【刚烈】`discard2` / `damage1`，`msgIdMap` 共 18 键（含 `session.cpp::encode_event_payload` 空 `reason` 兜底产生的 `evt`）。★**差集口径**：以「2.5 表基线全集 ∪ 服务端源码字面量」为分母，避免正则扫不到局部变量 / 初始化列表形态时「假通过」；未登记 key 统一降级为「原文 + `[未登记文案]`」。★`zhugelian` 是历史保留项：服务端源码零产生点（诸葛连弩的 card id 是 `zhugeliannu`，其额外出杀的 reason 是已登记的 `extra_sha`），`reasonMap` 与 `check_i18n_keys.py` 基线保留该键以防未来回归，但**不计入「源码枚举」分母**；方案书 2.5 表不得把它写成源码实测键。

### 2.6 验收步骤

> ★**完整可执行的验收步骤（含编译命令、脚本用法、人工项清单、过关判据）见
> `examples/sanguosha_client/docs/S10_ch2_测试与验收.md`**，本节只列判据摘要。
> 环境基准为 Windows + MSYS2 UCRT64（构建/安装命令见该文档 0.2 节，运行库部署见 0.3 节，Linux 差异见 5.3 节）。
>
> ★**本章验收边界（与 2.3 第 5 条一致）**：第 2 章不新增 QML 页面，`qml/main.qml` 保持 S9 占位。下表凡依赖页面控件（Ask 面板、`HeroPickPage`、`SeatTimerBar`、tooltip、武器槽）的项，**本章只判契约侧**——L1 静态扫描 / `MockGameClient` 假数据 / 无头客户端 JSON 快照；界面实调顺延到对应页面所属章节（第 4/8/9/10 章）复验，逐项归属与替代判据见 `S10_ch2_测试与验收.md` 第 3 节。★**不把「界面还没写」记成 FAIL，也不把「契约侧通过」冒充「界面已验」**。
>
> ★**V2-1 / V2-2 必须带全参数**：`test_s9_all.py` 不带 `--server-bin` / `--cwd` / `--headless` 时，端到端段记「必需项跳过」，脚本明确声明「跳过 ≠ 通过」；无参数的 `58 通过 / 0 失败 / 1 跳过` **不算过关**。
>
> ★**自动/人工分类以 `S10_ch2_测试与验收.md` 0.5 节为准**（本表「自动/人工」列是判据摘要）；界面侧判据按该文档 3.2 顺延表，不把契约侧通过冒充界面已验。

| 编号 | 验收项 | 方法 | 通过判据 | 自动/人工 |
|---|---|---|---|---|
| V2-1 | 契约脚本全绿 | `tests/test_s9_all.py` 带 `--server-bin/--cwd/--headless` 跑静态段（第 14 章 CI"每提交"档） | 既有 `S9-*` 项无新增 FAIL（含 `S9-G01/G02`、`S9-K*` Mock 契约项）；末尾**无"必需项跳过"** | 自动 |
| V2-2 | 无头回归不回归 | 同一条命令的端到端段 + 录像回放对拍 | 普通场 1 局 + PVE 1 局 + 录像逐帧 `state_fp` 对拍 + 三版本校验全通过，退出码 0 | 自动 |
| V2-3 | 真实联机字段断言（G-01/02/05/06） | 起服务端 + GUI 客户端打一局，导出 `currentAsk` 与 `players` 行的 JSON 快照 | `timeout_ms` 非空且 >0；`actor` 存在；`judgeArea` 在被乐不思蜀/闪电时非空；`equipSlots` 长度恒 5 且槽位与装备类型一一对应 | 人工 |
| V2-4 | 座位随事件刷新（G-04） | 脚本比对：一次伤害事件后，`players` 行的 `hp` 与 `state_` 中一致 | 逐事件一致，且全程无 `state_fp` 漂移 | 自动 |
| V2-5 | Ask 超时（G-03） | 服务端人为让一次 Ask 超时（不出牌等待 `timeout_ms`）。★本章实测方式：无头 `--script` 剧本里的 `wait_ms` 动作（保持连接、不应答、不启 `AutoPlayDriver`），命令见 `examples/sanguosha_client/docs/S10_ch2_测试与验收.md` 3.1②；「不用 `--auto-play`」等不到超时——进程会在 `inGame` 后先退出 | 收到 `askTimedOut`，面板禁用，`currentAsk` 清空；继续点击不再产生 `10021` | 人工 |
| V2-6 | G-04 不影响 fp | 源码检查：`refreshPlayersFromState()` 只写模型、不写 `state_` | 结论登记；录像回放每帧 `state_fp` 仍 100% 对拍 | 人工+审查 |
| V2-7 | GUI 数据加载（G-07） | 启动 `sgs_qt` 并进对局；再删掉 data 目录启动一次 | 有 data：手牌显示中文牌名与花色点数、座位显示武将中文名与势力；无 data：明确错误提示 + 占位显示，不崩溃 | 人工 |
| V2-8 | QML 可调入口（G-08） | QML 侧逐项调用并检查信号 | 模式列表、公告、人机房创建、排行榜、托管按钮均可触发并收到回包信号 | 自动+人工 |
| V2-9 | `CHOOSE_OPTIONS` 下发（G-09） | 构造【耀武】/【反间】场景（可用 `debug_tools` 指定武将） | `options` 非空且带 `option_id`/`option_label`；UI 能渲染并正确回传 | 人工 |
| V2-10 | 协议版本一致性 | 三版本校验 | G-09 上线后 `SGS_PROTOCOL_VERSION` 已 MINOR 递增，旧录像仍可回放（向后兼容） | 自动 |
| V2-11 | 技能数据可达（G-12） | QML 调 `heroInfo("liubei")` / `heroSkills("liubei")` | 返回刘备的中文名/势力/体力上限，以及【仁德】【激将】两条技能（含中文 `desc`、`locked=false`、`lord` 标记正确）；未加载 data 时返回空且不崩溃 | 人工 |
| V2-12 | 自己的标记/获得技能（G-11） | 对局中导出 `selfSeatInfo` | `marks` 与 `grantedSkills` 随 `MARK_CHANGE` 事件与开局下发同步更新 | 自动+人工 |
| V2-13 | 卡片描述（G-13） | 悬停【八卦阵】【丈八蛇矛】 | tooltip 显示中文效果文本；数据缺失时显示牌名 + 花色点数，不弹空白框 | 人工 |
| V2-14 | 攻击范围（G-14） | 装备【丈八蛇矛】（range=3） | 武器槽显示"范围 3"；非武器槽不显示范围 | 人工 |
| V2-15 | 文案全覆盖（2.5） | 静态检查脚本：扫服务端源码的 prompt/option_label/reason 字面量，与 `i18n.js` 键集合求差集 | 差集为空；界面上**不得出现任何英文 key 裸串**（人工核对一整局） | 自动 |
| V2-16 | **选将期现有契约核对** | 普通场与 PVE 各起一局，抓包核对 `AskPush(type=17)` → `GameStartPush` 时序 | `currentAsk` 在 `GameStartPush` 之前已带 `hero_candidates/timeout_ms/seat/actor`；QML `heroPicking` 由 `type=17` 推导，`GameStartPush` 后清位；全程无新增属性与新消息号 | 自动+人工 |
| V2-17 | 选将期 Mock 同契约 | 第 14 章契约一致性脚本 | `GameClient` 契约（属性 31 / 信号 51 / `Q_INVOKABLE` 41）为 `MockGameClient` 的子集，Mock 专有白名单仅 3 方法 + 3 信号（**无 G-20 新增项**，数量由 `check_s10_ch2.py` V2-17a 硬断言）；Mock 假 `currentAsk` 亦须带真实键 `type`/`seq`/`hero_candidates`/`min_choose`，「选将 → 开局」界面实调归第 4 章 | 自动 |
| V2-18 | `msg_id` 文案覆盖 | 静态检查扫服务端 `msg_id` 字面量，与 `i18n.js` 键集合求差集 | 差集为空；`round_start` 的轮次值走 `evt.value` 不走文案 | 自动 |
| V2-19 | 选将期占位降级 | Mock 只发 `AskPush(type=17)`、暂不回 `roomInfo` | `HeroPickPage` 仍渲染候选卡与倒计时，座位按本地 `seatCount` 生成占位、身份区显「身份分配中…」，无白屏、无崩溃、不卡房间页 | 自动+人工 |
| V2-20 | **事件码解码覆盖（C-01）** | 静态检查：`decode_event()` 的 `case` 集合 vs 服务端 `EVT_*` 全集（21 个） | 21 个事件码全部有 `case` 且 `return true`；`default` 只兜底未知码；`EVT_DYING`(8) / `JUDGE`(10) / `PINDIAN`(11) / `MARK_CHANGE`(15) / `CARD_SHOWN`(18) / `ASK_ANSWERED`(19) 不再被整条丢弃 | 自动 |
| V2-21 | **`msg_id` 全放行（C-02）** | L1 静态 `check_s10_ch2.py` V2-21a/b：case 20 无过滤、`msgIdMap` 与 Mock `kMsgIds` 同为 18 键（含兜底 `evt`）；「每条产生 `eventPushed(em)`」属行为级，由 V2-2 无头回归与第 4 章 Mock 实调承担 | 每条都产生 `eventPushed(em)`，`em.msgId` 与服务端一致；`round_start` 仍写 `evt.value=轮次`；其余不写 `value` 也不丢事件 | 自动 |
| V2-22 | **多目标 / 消耗牌透出（C-03）** | Mock 推带 3 个 `targets[]` 的 `EVT_CARD_USE` 与带 `costs[]` 的 `EVT_SKILL_FIRE` | `em.targets` 长度 3、`em.costs` 非空；`CardMoveEvt` 的 `fromArea`/`toArea`/`cards` 与 `msgId` 均透出（camelCase，QML 绑定键名）（10.3.4/10.3.5/10.3.6 依赖） | 自动 |
| V2-23 | **默认 Ask 时长属性（C-04）** | 打一局导出 `askTimeMsDefault` | 解析 `GameStartPush` field 11（优先）/ field 8（回退），`SnapshotPush` 内嵌 `GameStartPush` 同口径；与服务端 `cfg_.ask_time_ms_default` 一致；`MockGameClient` 同值；8.2.4 他人座位条据此收缩 | 自动+人工 |
| V2-24 | **Ask 状态广播契约与脱敏（C-06 / D-01）** | ① L1 静态检查 `AskStatePush`(0x1114) 编码函数的字段号集合 vs 白名单；② 契约一致性脚本 + Mock 假推送；③ 起服务端 + 两个真人客户端抓包核对广播范围（本章只判契约侧，真机实调随 V8-45/46） | 广播由 `issue_ask()` 走 `deliver_public` 到达房间**每个真人座位**，AI 无连接不误发；字段**只有** `ask_seq/decider_seat/actor_seat/ask_type/timeout_ms/turn_seat/phase_id`（field1..7），**零** `options`/`hero_candidates`/`card id`/`prompt`；协议 MINOR 已递增到 **`1.2`**、三版本校验通过、旧录像可回放 `state_fp` 零漂移；`GameClient` 与 `MockGameClient` 的 `askState`/`askStateReceived` 同签名 | 自动+人工 |
| V2-25 | **他人倒计时权威同步** | 两个真人客户端同时观战同一 8 人局的他人出牌阶段 | 两客户端 `askState` 的 `decider_seat`/`timeout_ms` 一致；`SeatTimerBar` 同步收缩、剩余秒数差 ≤1s；超时 / 应答 / 回合切换时同步清条 | 自动+人工 |

### 2.7 契约补充项与源码落点

**A. G-01…G-19 源码落点**

| 契约项 | 源码落点 | 基线状态 |
|---|---|---|
| G-01 `timeout_ms` | `game_client.cpp::onAsk` 读 field 9，缺省回落 15000 | ✅ |
| G-02 `actor` | `onAsk` 读 field 4 → `currentAsk.actor` | ✅ |
| G-03 `askTimedOut` | `game_client.cpp:1853` `onAskTimeout()` 清 `currentAsk_` 并发信号 | ✅ |
| G-04 座位随事件刷新 | `applyEvent()` 尾部 `refreshPlayersFromState()` + `refreshSelfSeatInfo()` + `playersUpdated`（1599-1606） | ✅ |
| G-05 `judgeArea` | `refreshPlayersFromState()`（1352-1364） | ✅ |
| G-06 `equipSlots` 恒长 5 | `refreshPlayersFromState()`（1325-1348），含 `range` | ✅ |
| G-07 GUI 加载规则数据 | `apps/sgs_qt/main.cpp::loadGameDataOrWarn()` 在 QML 建树前加载 | ✅ |
| G-08 `Q_INVOKABLE` 入口 | `game_client.h:145-228` 全量可调用（模式/PVE/公告/排行/托管/昵称/调试） | ✅ |
| G-09/G-10 选项与技能 id 下发 | `session.cpp::issue_ask`（651-722）+ `codec/game.cpp` field 3/7/8 | ✅ |
| G-11 `marks`/`grantedSkills` | `refreshSelfSeatInfo()` | ✅ |
| G-12 `heroInfo`/`heroSkills` | `game_client.h:191-192` | ✅ |
| G-13 卡牌中文描述 | `cards_desc_identity.json` 同步进 `sgs_core/data/` + `cardDesc()` | ✅ |
| G-14 `range` | `HandCardsModel::normalize()` + `equipSlots[].range` | ✅ |
| G-15 PVE `result` | `pveResult` 属性 | ✅ |
| G-16/17 距离 / 攻击范围 / 手牌上限 | `game_client.h:184-188` `distanceTo` / `attackRangeOf` / `handLimitOf` | ✅ |
| G-18 `lordSeat` | `game_client.h:93` `Q_PROPERTY(int lordSeat)` | ✅ |
| G-19 主公技中文模板 | `qml/js/i18n.js` 两条登记文案（`jijiang`/`hujia`，含 `{actor}` 占位） | ✅ |
| `MockGameClient` 镜像 | `GameClient` 契约 ⊆ `MockGameClient`（属性 31 / 信号 51 / `Q_INVOKABLE` 41 逐项对应）；Mock 专有白名单 = `setEventIntervalMs`/`pauseMockEvents`/`resetMock` 3 方法 + `askResolved`/`logLine`/`mockEventPushed` 3 信号（12.9 假数据规范所需）；**返回结构键亦须一致** | ✅ |
| `main.qml` / `pages/` | 仍是 640×480 的 S9 占位，`pages/` 目录尚未建立（UI 未启动） | — |

★**源码落点口径**：上表与 2.1/2.2 的行号均为基线快照，随提交会漂移；定位一律以**函数名 / 属性名 / 信号名**为准（如 `GameClient::onAskTimeout`、`GameClient::refreshPlayersFromState`），不得以行号作为验收判据。

**C. 契约补充项（遵循 2.4「只增不改 + Mock 同步」）**

★**状态口径**：**C-01…C-06（含 D-01）已在第 2 章全部落地**，`decode_event` 21 码全放行、`em` 扩展键、`msgIdMap`、`askTimeMsDefault`、`AskStatePush`(0x1114) 脱敏广播与双端 `askState` 契约、协议 MINOR `1.2`、`MockGameClient` 同步假事件均已具备；**C-07…C-14 仍未落地**，随第 6/7 章房间链 / PVE 链推进。表中「缺口（基线源码事实）」列记录的是**修复前的基线状态（历史留档，用于说明该补充项为何必要）**，不代表当前代码；当前实现见 2.7 A 表、`S10_ch2_测试与验收.md` 第 1 节与 L1 静态验收脚本 `tests/check_s10_ch2.py`。

| 编号 | 缺口（基线源码事实） | 受影响的 UI（若不做，程序员写完也不会触发） | 改动范围 | 优先级 |
|---|---|---|---|---|
| **C-01** | `game_client.cpp::decode_event()` 只实现 21 个事件码中的 **15** 个；`EVT_DYING`(8) / `EVT_JUDGE`(10) / `EVT_PINDIAN`(11) / `EVT_MARK_CHANGE`(15) / `EVT_CARD_SHOWN`(18) / `EVT_ASK_ANSWERED`(19) 落到 `default: return false`，**整条事件被丢弃** | 濒死求桃五步动画（3.7.2）、判定/八卦翻牌（10.3.1）、五谷丰登展示牌、技能标记增减（8.10.4）、响应牌飞入与「闪」字效（10.3.1 / 10.3.5 `RESPONSE` 态）、拼点预留（10.3.6） | 纯客户端解码：**只增 6 个 `case`**，不改协议、不改服务端；`MockGameClient` 补对应假事件 | **P0** |
| **C-02** | `decode_event` case 20 有 `if (msgId != "round_start") return false;`，其余 **17 个 `msg_id` 全部丢弃**；基线 `i18n.js` 无独立 `msgIdMap` | 战报 / 系统播报（5.5.2）、`turn_start` 回合提示（8.6.1）、`game_start` 开局揭晓字幕、`skip_phase` 提示；2.5 第 5 条与 V2-18 的差集检查 | 纯客户端：case 20 全放行 + `em` 增 `msgId`/`args` 键；`i18n.js` 增 `msgIdMap`（与 `reasonMap` 分开）；零协议改动 | **P0** |
| **C-03** | `decode_event` case 4 只解 `targets[0]`（`ts.first()`），case 12 未解 `targets[]`/`costs[]`；`em` 未透出 `fromArea`/`toArea`/`cards[]` | 10.3.4 多目标分叉指示线（官方要求指向**所有**目标）、10.3.6 技能 `costs[]` 消耗牌展示、10.3.5 处理区五态精确推导、8.11.9 本次移动张数 | 纯客户端：`GameEvent` 增数组字段（或直接在 `applyEvent()` 组装 `em` 时多填键）；零协议改动；10.3.5 已登记为可选增强 | **P1** |
| **C-04** | `GameStartPush` / `SnapshotPush` 已有 `ask_time_ms_preset`(field 8) / `ask_time_ms_default`(field 11)（`session.cpp:597-598` 填 `cfg_.ask_time_ms_default`），但客户端 `sgs_apply_game_start` **未解析**、`GameClient` 无对应 `Q_PROPERTY`；且 `AskPush` 由 `issue_ask()` **只 `deliver_to_seat(decider_seat)`**（`session.cpp:722`），**其他座位收不到别人的 Ask** | 8.2.4 他人座位 `SeatTurnStrip` 的倒计时条：无权威时长则只能静态满条，不能收缩、不能显秒数 | 纯客户端：解析已有字段 → `Q_PROPERTY(quint32 askTimeMsDefault)` + Mock 同步；**零协议改动**。若要他人条与真实 Ask 精确同步，需 **C-06 / D-01 服务端补丁**（1.3.1） | **P1** |
| **C-05** | `decode_event` case 20 把 payload field 2 一律 `toInt()` 当轮次；其它 `msg_id` 的 `args` 是文本 | 战报文案（5.5.2）、`skip_phase`/`reshuffle` 等播报内容 | 与 C-02 同批处理：`em.args` 保留原文，`round_start` 才转 `value` | P2 |
| ✅ **C-06 / D-01**（**服务端缺陷，第 2 章已关闭**，跨端；本行描述为修复前基线） | **官方标准：所有在场玩家都能看到当前出牌者的阶段与剩余出牌时间**。基线 `issue_ask()` 只 `deliver_to_seat(decider_seat, ...)`（`session.cpp:722`），`AskPush` 仅发给被询问者 → 其他座位既无 Ask 起点也无时长，8.2.4 的「参考计时/不显秒数」**不符合官方标准**。★主框架完全支持修正：`GameSession::deliver_public()` 已存在并调 `g_api_->broadcastRoom(room_id_, ...)`（`session.cpp:351-355`），`kMsgAskTimeoutPush`(0x1110) 已是广播（`session.cpp:1024`），框架另有 `broadcastRoomExclude` / `broadcastRoomList` / `broadcastGlobal` 三个重载 → **不是框架能力限制，是插件实现缺陷** | 8.2.4 他人 `SeatTimerBar`：补丁后**精确收缩 + 显示剩余秒数**；未补时按 8.2.4 D 临时降级为「参考计时 / 静态满条」，布局与紧挨关系不受影响 | 服务端新增**脱敏** `AskStatePush` 广播 + 协议 MINOR + 客户端 `askState` 属性 / 信号 + Mock 同步 + 三版本校验（展开设计见下） | ✅ **P0 已完成（第 2 章）** |

| **C-07**（房间链） | `GameClient::createRoom(cfg)` 调用 `roomService_->createRoom(..., false, QString(), ...)`，**硬编码 `encrypted=false` / `password=""`**，cfg 里的密码字段根本没被读；框架 `CreateRoomRequest{3=encrypted,4=password}` 与 `RoomService::createRoom` 均已支持 | 6.2 `CreateRoomDialog` 加密开关 / 密码框、4.5.3 B 加密房徽标 —— 不补则「创建加密房间」是**点了没用的假入口** | `modules/game` 透传 `cfg["encrypted"]` / `cfg["password"]` + `MockGameClient` 同步；**零协议改动** | P0（第 6 章） |
| **C-08**（房间链） | `GameClient::quickJoin(const QString& label = QString())` 把形参直传 `RoomService::quickJoin(const QString& category)`；框架 `RoomEngine::quick_join` 按 `r->category() != category` **精确匹配**，房间 category 恒 `sanguosha_identity`，**传 label 或默认空串必然匹配失败** | 6.1 / 4.5.3 B「快速加入」按钮 —— 不补则该按钮永远失败 | `modules/game` 改为固定 / 透传 `category="sanguosha_identity"`（形参名改准）+ `MockGameClient` 同步；**零协议改动** | P0（第 6 章） |
| **C-09**（房间链，**P0 第 6 章必做**） | `onRoomEventPush` case 1 / case 6 只置 `roomInfo_["is_same_ip"]=true`（房间级 bool），**未解 `PlayerJoinEvt.same_ip_with[]` / `SameIpMarkEvt.same_ip_with[]` 到具体座位** | 官方标准：同 IP 标记叠在玩家图片上；基线做不到，补齐前只能显房间级提示条（临时降级） | `modules/game` 解数组填 `players[].sameIpWith` + `MockGameClient` 同步；**零协议改动** | **P0**（第 6 章达标态，V6-20 / V6-26） |
| **C-10**（房间链） | `roomInfo` / `modeInfo` 无 `hero_packs[]` / `card_packs[]`；插件 `sanguosha_rooms.json` 有系统锁定项但 `GameConfigBrief` / `QueryRoomRsp` / `ModeInfo` 均不下发（服务端待办 **S-12**） | 6.3.1「用将 / 用牌」徽标、`PackPanel` —— S-12 补字段后需客户端解码才能换绑定 | `modules/game` 解码进 `roomInfo` / `modeInfo` + `MockGameClient` 同步；S-12 前走本地镜像降级，**页面零改动** | P1（第 6 章，可后于 S-12） |
| **C-11**（房间链，第 6 章必做） | `GameClient::createRoom(cfg)` 只把 `play_time_sec` 写进 `metadata`；插件 `onRoomCreated` 调 `build_default_config()` 重建 `rc->cfg_`，**不解析 metadata 的该键**；`allow_chat` / `allow_spectate` 建房请求里根本没有字段 → 建房面板这三项选了不生效 | 6.2 建房对话框的出牌时长 / 允许聊天 / 允许旁观 —— 不补则「选了没用」的假入口 | `modules/game`：建房成功且 `isOwner` 后补发一次 `updateRoomConfig({play_time_sec, allow_chat, allow_spectate})`（数值传选定值、三态显式 0/1、`seat_count` 传 0），成功后以 `ConfigChanged` + `queryRoom` 的服务端真实值刷新；`MockGameClient` 同步；**零协议改动**；S-13 到位后停用该补发 | P0（第 6 章） |
| ✅ **C-12**（房间链，**第 6 章已完成**；本行描述为修复前基线） | 主框架 `broadcastRoom` / `startTimer` 已具备，基线插件未广播等待房计时（**D-02**）；`roomEvent(int)` 只透 8/9 码值 | 6.3.2 的 `PrepareDeadlineBar` / `GraceBar` 达标态 | 与 **S-14** 同批：`modules/game` 解码 `RoomTimerEvt`(evt=11) 的 `remaining_ms/kind/seat` 进 `players[].prepareRemainingMs` 与 `roomTimer`，`MockGameClient` 同步；并行期的临时参考态已取消，**页面零改动** | ✅ **P0 已完成（第 6 章，V6-24 / M6-7）** |

| **C-13**（PVE 链，第 7 章） | 基线 `createPveSession(int seatCount,int playTimeSec,quint64 dbgSeed,const QString& dbgHero,int dbgSeat)` 只有 6 个 `PveCreateReq` 字段，无包类 / 禁将 / 点将 | 7.1.2 `PveSetupDialog` 的武将包 / 卡牌包 / 点将 / 禁将入口 | 依赖 **S-16**：`modules/game` 扩为接收配置对象（或新增 `createPveSessionWithConfig()`）、编码 field 7–10、解码 `PveCreateRsp` 回显实际生效值、`MockGameClient` 同步；S-16 前走旧 6 字段签名 + 本地默认值，选项标「待契约补齐」但**不做假入口** | P0（与 S-16 同批，第 7 章） |
| **C-14**（房间链，**P0 第 6 章必做**） | 基线 `roomEvent(int)` 只透 8/9 码值；`AskLeave` 的自动 `leaveRoom()` 在 6.3 表已有约定，但缺 `auto` 位、`OwnerChanged(evt=7)` 的即时 UI 刷新与 `RoomTimerPush.action` 解码 | 6.3.2 归零达标态：请离单人（含房主）、房主自动转移、房间继续等待（**D-03 / S-19**） | `modules/game` 解 `RoomTimerPush.action` / `AntiSquatEvt.auto`；主路径 `AskLeave(auto=true)` → **自动 `leaveRoom()`**（不弹确认框）、`OwnerChanged(evt=7)` 到达即时刷新房主金冠 / 非己踢人入口 / 开始按钮归属；兜底 `KickSuggest(auto=true)` → 房主自动回 `0x104E`（带幂等 `seq`）；`MockGameClient` 同步；**零协议改动、主框架零修改** | **P0**（第 6 章达标态，V6-28 / V14-8） |

★**C-07…C-14 随第 6/7 章房间链与 PVE 链落地**（不纳入第 2 章 V2 门禁）：全部是纯客户端 `modules/game` 补齐 + `MockGameClient` 同步、**零协议改动**；补齐前 UI 按 6.1.2 / 6.2 / 6.3.1 / 6.3.2 的降级方案实现，密码框禁用、快速加入显式传 category 且无房不自动建房、同 IP 只显房间级提示、包清单显本地镜像并标注来源、倒计时只显参考态不显编造秒数；PVE 设置在 S-16/C-13 到位前标「待契约补齐」但保存仍落本地、下一局自动生效，**不做任何假入口**。

**C-06 / D-01 展开：服务端补丁设计（★官方标准必达，且完全在主框架能力范围内）**

| 项 | 定稿 |
|---|---|
| **缺陷判据** | 游卡官方对局中，别人的出牌阶段其倒计时条全场可见，剩余思考时间可读；本基线只有被询问者收到 `AskPush`，其他座位连「谁在应答、还剩多久」都不知道。服务端插件「已开发完成」不等于实现正确（1.3.1）。 |
| **主框架能力证据** | ① `GameSession::deliver_public()`（`session.cpp:351-355`）内部即 `g_api_->broadcastRoom(room_id_, frame.data(), size)`；② `kMsgSeatStatePush`(0x1108)、`kMsgGameOverPush`(0x1106)、`kMsgAskTimeoutPush`(0x1110)、`kMsgGameLogPush`(0x1112)、`kMsgGameVersionBindPush`(0x1100) 全部走 `deliver_public`；③ `IGalaxyService` 提供 `broadcastRoom` **三个重载**（全体 / `excludePlayerId` / 指定 `playerIds` 列表）与 `broadcastGlobal`（`cpp_host.cpp:207-228` 已 thunk 注入）；④ `push_event()` 的「按座位视角比对、全同则广播否则逐座位单播」（`session.cpp:382-434`）就是现成的「公开状态广播 + 私有信息单播」范式。**零框架改动**。 |
| **补丁做法** | 在 `GameSession::issue_ask()` 内，**保留**给 `decider_seat` 的私有 `AskPush`（`deliver_to_seat`，含 `options[]` / `hero_candidates` / `cards` / `prompt` 等私有信息，**绝不广播**），**新增**一条 `deliver_public(codec::make_push_frame(kMsgAskStatePush, body))` 广播给房间全体。AI 座位无连接，`broadcastRoom` 天然只发真人，无需额外过滤。消息号**定稿 0x1114**（按现有 0x1100…0x1112 偶数序列顺延，`plugin_main.cpp` 空闲号已确认；`session.cpp` 定义 `kMsgAskStatePush`，总体方案书 2.4.1 / 8.9.1 消息号表已登记）。 |
| **推送字段（脱敏白名单）** | `AskStatePush{1=ask_seq, 2=decider_seat, 3=actor_seat, 4=ask_type, 5=timeout_ms, 6=turn_seat, 7=phase_id}`（服务端 proto 字段，snake_case）。★客户端 `askState` 的 `QVariantMap` 用 camelCase **7 键**：`askSeq`/`deciderSeat`/`actorSeat`/`askType`/`timeoutMs`/`turnSeat`/`phaseId`；`Q_PROPERTY` 的 NOTIFY 为**零参信号 `askStateChanged()`**，另有 `askStateReceived(QVariant)`；双端与 Mock 同键名。★`make_push_frame` 本身**无 msgId 白名单**（任意 uint16 无条件成帧），本表「白名单」指字段号 1..7 与总体方案书 8.9.1 消息号表。★**禁止**包含 `options` / `option_ids` / `option_labels` / `hero_candidates` / 任何 `card id` / `prompt` 明文 / 手牌 / 判定区内容 —— 否则泄露暗牌与候选武将，违反官方信息可见性规则；与 `filter_event_for()` 的暗牌过滤纪律同源。静态检查 V2-24 扫编码函数字段号白名单。 |
| **时钟（无需跨进程对时）** | 客户端收到 `AskStatePush` 即起本地 `QElapsedTimer` 单调钟，`remaining_ms = max(0, timeout_ms − elapsed)`；误差仅单程网络延迟，可接受。**禁止**直传服务端 `now_mono_ms()` 绝对值（各进程单调钟基准不同，2.5 第 6 条禁 wall clock）。本人座位仍优先 `currentAsk.timeout_ms`；二者同源不重复起 Timer。 |
| **结束 / 清条** | 共 **6 处清条**：① `AskTimeoutPush` → `onAskTimeout()`；② 应答事件 `EVT_ASK_ANSWERED`(19) 与回合切换 `EVT_TURN_CHANGE`(1) → `applyEvent()`；③ 应答成功 `AnswerRsp(code=0)` → `onAnswerRsp()`；④ 离房/复位 → `resetRoomState()`；⑤ 对局结束 → `onGameOverPush()`；⑥ 重连 → `applySnapshot()`（`clearAskState()` 仅在非空变空时发信号）。★`EVT_PHASE_CHANGE`(2) **不触发清条**（阶段切换在回合内频繁发生会闪烁），仅作阶段展示。★`SnapshotPush` 本期**不解码 `active_ask_state`**（走「服务端重连后补发一次当前状态」这一支），收到快照先清残留条；重连窗口内他人条显暗态，不编造秒数。 |
| **双端同步（按 2.4）** | `sgs_game.proto` 增 `AskStatePush` 字段号注释；`SGS_PROTOCOL_VERSION` **MINOR 递增**；`GameClient` 增 `Q_PROPERTY(QVariantMap askState)` + `askStateChanged()` / `askStateReceived(QVariant)` 信号（只增不改）；`MockGameClient` 同签名与假推送；三版本校验；旧录像仍可回放（该推送是**纯展示态**，不写 `state_`、不入 `fp`、不影响录像对拍）。 |
| **客户端切换点（零结构改动）** | 8.2.4 `SeatTurnStrip` 的时间源优先级：`askState`（权威）→ `askTimeMsDefault`（C-04 兜底）→ 静态满条。补丁到位后**只换一个绑定**，自动从「参考计时/不显秒数」升级为「精确收缩 + 显示剩余秒数」；页面、控件、配色、几何零改动。 |
| **验收** | **V2-24（契约 + 脱敏静态检查）、V2-25（清条 / Mock 假推送 / 双端一致）已在第 2 章收口**；V8-45（8 人局他人倒计时全场同步与秒数）、V8-46（隐私：他人不得看到私有选项）仍属第 8 章真机实调；V14-5 改判「复核 D-01 收口证据与真机实调结论」。 |
| **排期定位** | ★**已在第 2 章落地**：服务端脱敏广播、协议 MINOR `1.2`、双端 `askState` / `askStateReceived` 契约、Mock 假推送、L1 静态验收与无头回归全绿。D-01 服务端缺陷已关闭；第 8 章只剩 `SeatTimerBar` 绑定切到达标态 + V8-45 / V8-46 真机实调。 |

**D. UI 开工条件（按本文档执行）**

| # | 条件 | 判据 | 处理方式 |
|---|---|---|---|
| 1 | 基线契约可用性 | 2.7 A 表逐项核对通过 | 已具备 |
| 2 | C-01…C-05 的事件源 | `decode_event` 21 码全放行、`em` 键补齐、18 个 `msg_id` 全登记；`MockGameClient` 提供等价假事件 | ✅ **第 2 章已完成**（1.5.1 第 2 章推进步骤）；`MockGameClient` 同步 1..21 码假事件；L1 静态验收全绿；UI 侧对未登记码仍按 10.3.2 第 2 条降级不报错 |
| 3 | 设计系统就绪 | `SgsTheme.qml` / 主题包 / `SgsArtProvider` / `SgsAudioProvider` / `FontFx` / 官方国风构件；两个 qrc 建立 | 第 3 章 |
| 4 | 骨架与路由就绪 | `main.qml` 状态机（含 UI 本地 `heroPicking` / `matching`）、`StackView`、全局 Toast/Dialog、15 个页面占位（含 `MatchPage` 两态）、`matching` 本地态、`QT_QPA_PLATFORM=minimal` 可启动 | 第 4 章 |
| 5 | 覆盖对拍与交付判定 | 14.8 落位表逐项核对、14.9 前置动作完成 | 第 14 章 |
| 6 | **C-06 / D-01 服务端补丁** | `AskStatePush`(0x1114) 广播落地、协议 `1.2`、双端 `askState` 契约与 Mock 同步、V2-24 / V2-25 全绿、无头回归 `state_fp` 零漂移 | ✅ **第 2 章已落地，D-01 缺陷已关闭**（1.3.1 / 14.9）；V8-45 / V8-46 仅剩第 8 章真机实调，V14-5 改为收口复核 |

**纪律**：第 5–10 章消费第 2 章暴露的字段；若发现新的契约缺口，按 2.4「只增不改 + 双实现同步」补充并登记进 2.7 C 表，**不因章节编号或既有结论而受阻**。所有补充项必须同步 `MockGameClient`，保证第 4 章「QML 零改动切换」仍成立。

---

## 3. 设计系统与自绘资源体系（约束② 的落地）

**本章目标**：把"除武将框大图、手牌区大图外一律不用图片"变成一套**可执行、可检查**的体系，而不是口头约定。

### 3.1 主题单例 `SgsTheme.qml`

- 唯一来源：`SgsTheme`（`pragma Singleton`）集中定义颜色、字号、间距、圆角、动效时长、尺寸表。**QML 任何位置禁止写字面量颜色/字号**（红线）。
- **模块归属**：`SgsTheme` 与 `SgsIcons`（字形表）同属只读主题派生数据，一并注册在 **`Sgs.Theme`** 单一模块下（`qmlRegisterSingletonType(QUrl(...))`，一个模块可挂多个单例）；C++ 侧实例化的 `SgsThemeStore` / `SgsAudio` 注册在 **`Sgs.Core`**（`qmlRegisterSingletonInstance` + `CppOwnership`）。不为字形表另开 `Sgs.Icons` 模块。
- 关键色板（自绘控件的唯一取色入口）：

  | 语义 | 用途 |
  |---|---|
  | 势力色 | 蜀 / 吴 / 魏 / 群 / 晋 / 神（预留，与 `sgs::Kingdom` 六值一一对应） |
  | 身份色 | 主公 / 忠臣 / 反贼 / 内奸 / 未知（`sgs::RoleId`，未知 = 灰） |
  | 状态色 | 横置 / 翻面 / 托管 / 离线 / 逃跑 / 阵亡 |
  | 卡牌色 | 黑桃 / 红桃 / 梅花 / 方片（`sgs::Suit`）+ 基本 / 锦囊 / 装备（`sgs::CardType`） |
  | 语义色 | 成功 / 警告 / 危险 / 禁用 / 高亮（可点） |

- **尺寸表驱动自适应**：所有控件尺寸从 `SgsTheme.size(name)` 取，窗口缩放只改一个 `scaleFactor`，实现 F-51。

- **比例常量（唯一来源）**：`SgsTheme.ratio.hero`（武将 **3:4**）与 `SgsTheme.ratio.card`（手牌 **62:87**，官方标准版卡牌 6.2×8.7cm）是全工程仅有的两个宽高比常量，另有 `ratio.focusHero / focusCard` 两个裁剪焦点（3.4 / 8.2.3）。座位卡、本人武将框、手牌与占位框的全部派生尺寸由它们推导；用户源图任意比例由 `SgsArtProvider` 裁剪归一化，后期改比例只动主题包的 `ratio.*`。

- **主题包（唯一来源）**：`SgsTheme` 不内嵌色值，而是把语义令牌映射到 `resources/theme/<name>.json`；`default.json` 随程序分发，缺包 / 缺字段一律回落到它。新增 `loadTheme(name)`、`themeRevision`（版本戳）、`Image.cache:false`，支持**运行时切换且即时生效**（3.8.7）。改配色只需替换一个 JSON，QML 与 C++ 零改动。
- **逻辑像素与设备像素（★桌面端适配的前提）**：本文全部 `W / H / dp` 均指 **Qt 逻辑像素**，不是物理像素。
  - `apps/sgs_qt/main.cpp` 必须在构造 `QGuiApplication` **之前**设置 `QGuiApplication::setAttribute(Qt::AA_EnableHighDpiScaling)` 与 `Qt::AA_UseHighDpiPixmaps`；Qt 5.15.2 下未设置时，Windows 125%/150% / 2K·4K 屏会出现「界面物理尺寸偏小、文字发虚、四区公式按物理像素算导致比例失真」。★该要求已落地并由 V3-22 静态 + 运行期双重把关（`QT_SCALE_FACTOR` 四档实测 `dpr` 精确等于缩放比）。
  - `SgsTheme.dp(x)` = `x · s · devicePixelRatio` 的**逻辑像素**换算由 Qt 统一完成；QML 侧禁止读 `Screen.pixelDensity` 自行算缩放，禁止写 `pixelDensity` / `devicePixelRatio` 字面量。
  - 多显示器混合 DPI：窗口跨屏时以**当前所在屏**的 `devicePixelRatio` 为准重算 `s`，四区几何按逻辑视口重新分配，不重建对局、不重发协议。
- **窗口尺寸口径**：`W, H` 取 `ApplicationWindow` 内容区（不含系统标题栏）；全屏 / 最大化 / 手动拉伸走同一套 4.5.5 与 4.5 公式，不做「全屏专用布局」。

### 3.2 自绘控件清单（一律不用图片）

| 控件 | 承载功能 | 自绘手段 | 备注 |
|---|---|---|---|
| `HpBar` | F-25 血条 | `Row` + 自绘心形/菱形单元（`Shape`/`Path`），按 `hp`/`maxHp` 渲染实心/空心；护甲位预留 | ★血量上限可能 >4（如 5 血武将），必须按 `maxHp` 动态数量，**禁止写死 4 格** |
| `CountdownBar` | F-31 Ask 倒计时 | `Rectangle` 宽度按剩余 ms 比例 + 颜色分段（>50% 绿、>20% 黄、≤20% 红） | 单调钟驱动；`timeout_ms` 来自 G-01 |
| `SeatTimerBar` | F-31 他人座位倒计时条（8.2.4） | 轨道 `bg.control`、滑块 `action.primary.from→to` 线性渐变、高 `clamp(round(0.035·H), 5, 7)`dp；剩余 <25% 转 `danger`；**达标态显示「N s」剩余秒数**（`askState` 权威），临时降级态不显秒数 | 与阶段文字零间距紧贴；单调钟；C-06 未补时用 `askTimeMsDefault` 参考计时，C-04 亦未补时静态满条 |
| `PhaseGlowLabel` | F-30 他人座位阶段文字（8.2.4） | `font.calligraphy` 金字 + `Text.style: Outline` 双层描边（`fx.gold` 外 / 暗棕内）+ 2 层半透明金矩形 `opacity` 呼吸；阶段切换时 240ms `scale 1.0→1.06→1.0` 入场，**不常驻循环** | ★零 `Glow`/`Blur`/`Shader`（3.7.4）；语义色全部 `SgsTheme.fx.*` |
| `RoleBadge` | F-26 身份标记 | 圆角矩形 + 中文单字（主/忠/反/内/？）+ 身份底色 | 未亮身份显示"？"灰底，阵亡或 `roleRevealed` 后显真身份 |
| `JudgeMark` | F-28 判定区图标 | 圆角矩形 + 中文牌名（`乐`/`电`/`兵`）+ 边框色按牌类型 | 由 `judgeArea` 的 `nameCn` 取首字，★禁止按 `code` 硬编码图标 |
| `EquipSlotView` | F-27 装备区 | 5 个固定槽位框 + 槽内中文名缩写 + 类型色边框；空槽虚线框 | 武器额外显示攻击范围 `range` |
| `StatusMarks` | F-33 状态标记 | 横置（旋转菱形）/ 翻面（背面纹）/ 托管（齿轮）/ 离线（断链）/ 逃跑（逃跑符）全部 `Shape` 自绘 | 可叠加多个，按固定顺序排列 |
| `PhaseIndicator` | F-30 阶段指示 | 6 段进度条（准备/判定/摸牌/出牌/弃牌/结束），当前段高亮 | 阶段值来自 `phaseId`（`sgs::Phase`），`SKIPPED=255` 显示"跳过" |
| `SuitRankTag` | 花色点数 | 花色符号（♠♥♣♦ 用字体字符）+ 点数文本 | 红桃/方片红色，黑桃/梅花黑色（**用字体字符，非图片**） |
| `CardFrame` | 卡牌外框 | 圆角矩形 + 类型色 + 牌名/花色点数文本 | 手牌区大图用图片；**小图（装备栏缩略、判定、候选）一律用本自绘框** |
| `TurnRing` | F-24 当前回合指示 | 座位外发光边框 + 方向性脉冲动画 | 由 `turnSeat` 驱动 |
| `TargetHighlight` | F-34 合法目标高亮 | 座位外圈描边 + 呼吸动画 | 高亮集合**只能**来自 `queryLegalTargets()` |

### 3.3 图标与字形

1. **首选自绘**（`Shape`/`Canvas`/`Item` 组合），无外部依赖、随主题换色。
2. **次选字体字符**：花色符号、箭头、三角等用 Unicode 字符 + 内嵌字体（`resources/fonts/`，未内嵌时回落系统字体）。
3. **禁止**：任何位图图标、背景纹理、进度条贴图、按钮贴图。

### 3.4 `SgsArtProvider`（图片归一化唯一入口）

- 类型：`QQuickImageProvider`（`QQmlEngine::addImageProvider("sgs", provider)`），QML 侧统一 `source: "image://sgs/hero/guanyu@standard"` / `"image://sgs/card/sha"`。
- 映射规则（与 1.4 命名规范一一对应）：
  - 武将：`hero/<hero_id>` → `images/heroes/<pack>/<base>__<pack>.png`
  - 卡牌：`card/<code>` → `images/cards/<pack>/<code>.png`
  - 牌背：**自绘**（`CardBack.qml`），不走 provider
- **查找优先级**：① `SGS_ART_DIR` 外部资源目录 → ② 安装目录 `<exe>/../share/sanguosha/images`（`cmake --install` 落盘，与总体方案书 2.6.1 运行时布局一致）→ ③ 内嵌 qrc `:/art/images` → ④ 无图时返回 **1×1 全透明**，占位画面由 QML 常驻底层绘制（`HeroSilhouette` / `CardFrame`，见下）。
- ★**占位为什么由 QML 承担而不是 provider 返图**：3.5 的兜底纪律要求「QML **不写**"资源是否存在"的分支」。若 provider 返回一张画好的占位图，QML 就分不清"真图"与"占位图"，无法在占位图上叠加依赖数据的「武将中文名 / 势力字 / 牌名 / 花色点数」。常驻底层方案零分支、零跳动（几何由 `SgsTheme.size()` 决定，与有无图无关），且占位随主题包换色。

**★裁剪归一化算法（用户图任意比例 → 程序规定比例）**

用户提供的图片**不要求**预先裁成目标比例；provider 在读图后统一执行：

```
目标比例 r = (hero ? SgsTheme.ratio.hero : SgsTheme.ratio.card)，源图尺寸 W_s × H_s
             （默认 0.75 = 3:4 / 0.71264 = 62:87；★比例不得写成 C++ 常量，必须读主题包）
if W_s / H_s > r :                       # 源图过宽 → 裁左右、保留全高
    W_c = round(H_s · r); H_c = H_s
    x0  = round((W_s - W_c) / 2); y0 = 0
else :                                   # 源图过高 → 裁上下、保留全宽
    W_c = W_s; H_c = round(W_s / r)
    x0  = 0; y0 = round((H_s - H_c) · focusY)
focusY（垂直焦点）：取 SgsTheme.ratio.focusHero（默认 0.30，偏上，保住头部与立绘主体）
                    / SgsTheme.ratio.focusCard（默认 0.50，居中）
① 按 (x0, y0, W_c, H_c) 居中裁剪 → ② 等比缩放到目标框（PreserveAspectFit，禁止拉伸）
③ 返回已归一化的 QImage；QML 拿到的永远是 ratio.hero / ratio.card 比例的图
```

- ★**统一采用「先裁剪后缩放」**：图片一律填满目标框，不留空边、不拉伸；`QImage` 输出比例恒等于 `r_h` / `r_c`，占位框与图框视觉等大。上文算法第 ② 步的 `PreserveAspectFit` 指「等比」语义；由于第 ① 步已把源图裁成目标比例，C++ 实际用 `scaled(tw, th, IgnoreAspectRatio, SmoothTransformation)` 填满而不产生形变（`th` 由 `tw / r` 反算）。
- 禁止 `PreserveAspectCrop`（QML 自带裁剪不可控、会裁掉头部），**该禁令同时适用于 QML 的 `Image.fillMode`**：裁剪只在 C++ provider 内做一次，QML 一律 `Image.PreserveAspectFit` + `cache:false`；`focusY` 是唯一可调参数，落在 `SgsTheme.ratio.focusHero / focusCard`。
- ★**兜底常量例外（2026-11-15 复审登记，D3-4）**：`SgsArtProvider.cpp` 保留四个 `constexpr` 兜底值（`0.75` / `62÷87` / `0.30` / `0.50`），**仅在主题包彻底损坏、`ratio.*` 全部取不到时**生效；主路径必须走 `tokenNum("ratio.hero"/"ratio.focusHero"/...)` 读主题包（V3-14c 定量回归锁：临时包把 `ratio.hero` 改成 0.5，输出比例必须跟着变）。
- **红线**：QML 禁止直接拼 `qrc:/art/...` 路径；占位框尺寸 == 图框尺寸，缺图零跳动（3.5）。

### 3.5 资源兜底用例（强制验收项 · 软件兜底，零用户资源可跑完整一局）

| 场景 | 期望表现 |
|---|---|
| **武将图缺失**（含整个 `images/` 为空） | 自绘 `HeroSilhouette.qml`：**浅色（宣纸米白 `color.card.paper`）背景 + 正中一个暗黑人形剪影**（`color.ink.silhouette`，`Shape` 绘制头 / 肩 / 躯干 / 双臂的归一化路径，不占图片配额），底部叠加武将中文名与势力字，保证信息不丢失；尺寸与图框完全一致，**布局零跳动** |
| **卡牌图缺失** | 自绘 `CardFrame`：按**三国杀官方卡牌背景**——羊皮纸米白底 + 金描边 + 类型色顶栏 + 细回纹底纹（`Gradient` + `Shape` 静态路径自绘，不用 `Repeater` 逐项建树）+ 卡面内阴影；**牌名（`nameCn`）大字居中靠上**，下方为花色点数与类型名；武器追加「范围 N」。尺寸与牌图一致 |
| 只有部分武将 / 卡牌有图 | 有图显图、无图显上两行的占位，混排不跳动、不错显其它包图 |
| 图片比例不符（1:1 / 16:9 / 9:16） | 按 3.4 裁剪归一化到 `r_h` / `r_c`；武将头部不被裁掉；不拉伸、不留边 |
| **音频全部缺失** | `SgsAudioFallback` 程序合成默认音（3.9.4）；对局可完整进行，无报错、无阻塞、无"音频加载失败"提示 |
| **主题包缺失 / 字段缺失** | 回落 `default.json`，全页面保持可读配色；不崩溃、不出现无色控件 |
| **字体缺失** | 回落系统字体，不出现方框乱码 |
| `SGS_ART_DIR` 指向空目录 | 回落内嵌资源与默认兜底，无报错 |
| `hero_id` 含 `@jxts`（界限突破，S10.1） | 命中 `heroes/jxts/guanyu__jxts.png`；缺失则占位，**不得**错显标准包图 |
| **清空全部用户资源**（`images/` `audio/` `theme/` `fonts/`） | Mock 模式完整跑一局：界面、动画、音频占位、配色全部正常，零崩溃零白屏（V3-12 / V3-13） |

> ★**兜底纪律**：① 所有兜底在 `SgsArtProvider` / `SgsAudioProvider` / `SgsTheme` 三层 provider 内完成，QML **不写**"资源是否存在"的分支；② 兜底产物与真实资源**同尺寸、同语义、同交互**，后期补资源只放文件、不改代码；③ 任何资源缺失都不得改变布局几何。
>
> ★**零分支的准确实现（2026-11-15 修复，D3-2）**：provider 缺图返回 **1×1 全透明**，此时 `Image.status` **仍是 `Image.Ready`**（加载成功），因此 QML **绝不能**用 `status === Image.Ready` 或 `visible: !heroImage.visible` 判显隐——那会把常驻自绘剪影一起藏掉，零资源下武将中文名 / 势力字全部丢失。正确做法是「`HeroSilhouette` 常驻底层 → `Image` 叠上层」，透明图自然透出剪影；源码顺序即 z 序，几何不变、零跳动。

### 3.6 用户资源白名单与软件兜底（★用户明确约束，最高优先级）

**位图仍只允许 2 类**（约束② 红线不变），除此之外一律自绘 / 字体 / 字特效动画：

| 允许 | 位置 | 命名 | 用途 |
|---|---|---|---|
| ① **武将图**（框里的大图） | `resources/images/heroes/<pack>/` | `<base>__<pack>.png` | 座位武将框、选将卡 |
| ② **手牌区的牌图**（可选扩展，当前未启用） | `resources/images/cards/<pack>/` | `<code>.png` | 预留：手牌区大图、出牌/判定的中央展示、选牌面板 |

> ★牌背**不具特征性**，采用**自绘**（`CardBack.qml`），不占图片配额，故白名单为 **2 类**。

**非位图资源白名单**（不受约束② 限制，但同样受"缺失即兜底"约束）：

| 类别 | 允许位置 | 允许格式 | 缺失兜底 |
|---|---|---|---|
| ③ 音频 | `resources/audio/{bgm,sfx,voice}/**` + `subtitles.json` | `.ogg` / `.wav` / `.json` | 程序合成默认音 / 不显示字幕（3.9.4） |
| ④ 主题包 | `resources/theme/*.json` | `.json` | 内置 `default.json`（3.8.7） |
| ⑤ 字体 | `resources/fonts/*` | `.ttf` / `.otf` | 系统字体回落 |

> ★**白名单是「允许」不是「必须」（2026-11-15 复审定稿，D3-5）**：第 8 章手牌区终态为 `CardFrame.qml` 纯自绘——牌名 / 花色点数 / 类型名 / 武器范围都是**依赖数据的动态文本**，用一张位图盖掉会造成信息丢失，与 3.5「缺图兜底保证信息不丢失」相悖。`image://sgs/card/<code>` provider 通道保留为能力面，但当前无 QML 消费点；`images/cards/` 目录只放命名规范说明，不放占位位图。若将来接入牌图，必须同时保留自绘文字层，且仍走 `cache:false`。

**★用户资源总红线**：凡需要用户提供的资源文件（武将图、卡牌图、武将技能/阵亡/出牌等音频、主题包、字体），**程序一律软件兜底**——即使用户一个文件都不提供，也要能正常启动、跑完整一局、看得懂界面、听得到占位反馈。禁止因缺资源崩溃、白屏、静默失效、布局跳动或弹出"资源缺失"错误框。

**明确禁止用图片的一切**（列举即为红线，静态检查逐项排除）：

| 禁止项 | 替代方案 |
|---|---|
| 乐不思蜀 / 闪电 / 兵粮寸断的判定图标 | `JudgeMark` 自绘：圆角矩形 + 中文首字（乐/电/兵）+ 类型色边框 |
| 装备区装备图（武器/防具/马/宝物） | `EquipSlotView` 自绘：槽位框 + 类型色 + 中文缩写（如"偃月刀"）+ 武器显"范围 N" |
| 身份标记按钮（主/忠/反/内） | `RoleBadge` 自绘：圆角矩形 + 单字 + 身份色 |
| 血条 / 护甲 | `HpBar` 自绘：按 `maxHp` 动态数量的心形/菱形单元 |
| 倒计时条 | `CountdownBar` 自绘：矩形宽度按剩余 ms + 颜色分段 |
| 技能标记、状态标记（横置/翻面/托管/离线/逃跑） | `StatusMarks` 自绘 `Shape` |
| 花色符号（♠♥♣♦） | **字体字符**（Unicode U+2660/2665/2663/2666），红黑着色 |
| 八卦阵的卦象（☰☷☵☲…） | **字体字符**（Unicode U+2630–U+2637） |
| 一切图标（按钮/箭头/齿轮/断链） | 自绘 `Shape` 或字体字符 |
| 背景纹理、进度条贴图、按钮贴图 | `Gradient` / `Rectangle` 自绘 |
| **武将/卡牌缺图时的占位图** | ★**不得用位图占位**：`HeroSilhouette.qml` / `CardFrame.qml` 自绘（3.5） |
| **技能特效、卡牌特效的位图动画** | **字体特效动画**（`FontFx`），逐帧图/序列帧/WebP 动图一律禁止 |
| SVG 矢量图 | 同样禁止（按约束②，一律自绘或字体） |

**静态检查 V3-1（升级版）**：`resources/images/` 下只允许 `heroes/**`、`cards/**` 两类路径；全仓库检索 `.png/.jpg/.jpeg/.bmp/.webp/.svg/.gif/.apng` 除这两类外**零命中**；`resources/audio/` 下只允许 `.ogg/.wav/subtitles.json`；`resources/theme/` 下只允许 `.json`。★牌背已改自绘，不得出现 `card_back.png`；不得出现任何"占位用"位图。

### 3.7 字体特效动画体系（FontFx）—— 零资源 · 性能优先

**原则**：把"炫酷"建立在**文字排版 + 原生属性变换 + 官方语义色**上，而不是图片序列或 shader。★**全部动效零位图、零音频序列帧、零 Shader、零额外 FBO**：只用 `NumberAnimation` / `SequentialAnimation` 作用于 `x / y / scale / opacity / rotation / color / border.color`，这些属性动画走 Qt Quick 渲染线程，不产生离屏纹理与逐帧重绘。视觉靠「中央区大号书法字 + 官方语义色（`fx.*`）+ 冲击缩放 + 双层描边」撑住，**不用高斯模糊、不用粒子堆、不用全屏震动**，做到性能优先而观感不差太多。

#### 3.7.1 `FontFx` 通用组件（廉价手段白名单）

`qml/fx/FontFx.qml`：输入 `text / fontStyle / colorScheme / duration`，输出可复用文字动画。

**七种模式（覆盖下表全部廉价手段，是本组件的完整能力面）**：`impact`（冲击缩放）/ `slide`（斜切冲入 + 位移）/ `floatUp`（上浮飘字）/ `wave`（逐字错位）/ `flip`（翻牌）/ `glowBreath`（呼吸高亮）/ `overlay`（覆盖罩）。`reduceMotion == true` 时全部直接跳终态。

| 手段 | 廉价实现 | 成本 |
|---|---|---|
| 文字描边 | `Text.style: Text.Outline` + `styleColor` 取 `SgsTheme.fx.*` | CPU 文字描边，**不开 `layer`** |
| 冲击缩放 | `scale 1.4→1.0` + `opacity 0→1`，`Ease.OutBack`，≤280ms | 单 Item 属性动画 |
| 位移 / 斜切 | `x/y` + `rotation` 属性动画；曲线用**两段线性**近似贝塞尔，不用 `PathAnimation`。★若目标 Item 用了 `anchors`（animate 会被 anchor 覆盖，起始帧跳到原点），位移必须改走 `Translate` 变换的 `x/y` | 单 Item |
| 呼吸高亮 | **2 层同尺寸半透明 `Rectangle`** 的 `opacity 0.15↔0.35`（替代 `Glow`/`DropShadow`） | 2 个 Item，无 FBO |
| 冲击波 | **单个**圆角 `Rectangle`（`border` + `radius`）`scale 0→2.2` + `opacity 1→0` | 1 个 Item |
| 覆盖罩 | **单个**半透明 `Rectangle` 的 `opacity 0→0.45→0`（银 / 金 / 朱砂） | 1 个 Item |
| 逐字错位 | ≤4 个 `Text` Item，由**同一条** `NumberAnimation` 驱动一个进度属性、各段按 `index` 取相位，**不逐字建树、不开 `SequentialAnimation` 串行** | ≤4 个 Item |
| 翻牌 | ★Qt Quick 2 的 `Item` **没有** `rotation.y` 属性（那是 Qt Quick 3D / Qt6 写法），必须用 **`Rotation` 变换绕 Y 轴**：`axis { x: 0; y: 1; z: 0 }`、`angle 0→180`，配合 `origin` 取 Item 中心，加 `opacity` 过渡；单 Item + 1 个 transform | 1 个 Item + 1 个 transform |
| 座位反馈 | 目标座位**单个** `Rectangle` 的 `opacity` 闪烁；★**取消屏幕震动** | 1 个 Item |
| 粒子 / 碎散 | **取消**；用「整块覆盖层 `opacity→0` + `scale 1→1.04`」等价表达 | 0 个新增 Item |

#### 3.7.2 指定场景的特效方案（逐场景定稿 + 全牌类，全部零图片）

> ★**本章范围（2026-11-15 复审定稿，D3-12）**：本节是**视觉表现规格**（每个场景该长什么样），
> 其**场景挂接属第 10 章**（`EventFxLayer` + `FxRegistry` → 10.5 插入点 → `SgsAudio.play()`）。
> 本章只交付 `qml/fx/FontFx.qml` 的七种廉价手段**能力面**与展厅的七个触发按钮；
> `GamePage` 的 `EventFxLayer` 目前是 `enabled:false` 的空占位，不得据此判定 V3-21 / V3-12
> 的「逐场景触发」已通过。对应验收项一律改标「顺延第 10 章，不冒充通过」。

| 场景 | 触发 | 特效实现（纯属性动画） |
|---|---|---|
| **【杀】** | `EVT_CARD_USE` 且 `code=="SHA"` | 血红大号「**杀**」字（占中央区 1/3 高）从右侧斜切冲入（`x/rotation`）→ 冲击缩放落地 → **两层半透明朱砂矩形 `opacity` 呼吸 2 次** → **单个圆角矩形环 `scale 0→2.2 + opacity→0`** → 目标座位单个矩形 `opacity` 闪烁。全程 ≤600ms |
| **【丈八蛇矛】** | 两张手牌当杀（`group_id ≥ 1`） | 金色「**丈八蛇矛**」4 字横排错位入场 → 中央「视为【杀】」小字角标 → 两枚**自绘牌背** `Rectangle` 从两侧向中间并聚 → 合并瞬间**双层金色矩形 `opacity` 呼吸** + 单环缩放。**不画蛇矛图形** |
| **【八卦阵】** | `EVT_JUDGE` 且 `skill_id=="bagua"` | 金色 **☰**（U+2630）居中，边 `rotation` 边 `scale` → 判定牌翻出 → 命中时 ☰ `opacity` 提亮 +「视为【闪】」字样；未命中 ☰ `opacity→0` 散开。八卦八字符 U+2630–U+2637 全用字体字符 |
| **【闪】** | 响应牌为 `SHAN` / `viewas_skill=longdan/qingguo` | 银白「**闪**」字斜掠 + **单个半透明银色覆盖罩**展开 240ms → 消散；转化技角标「视为【闪】」 |
| **【桃】/【酒】** | `RECOVER` / `RESPOND_TAO_*` 应答 | 翠绿「**桃**」/ 琥珀「**酒**」字上浮 + `+1` 飘字 + 血条逐格点亮；【酒】附单个金环 `scale`，不叠加杀特效 |
| **【无懈可击】** | `RESPOND_WUXIE` / `EVT_CARD_USE` | 金色「**无懈**」二字横排 + **单个半透明金色覆盖层**横贯中央 → 被抵消的牌位降 `opacity` 后退 → 覆盖层整体 `opacity→0 + scale 1→1.04`（**取消 12 个光点**） |
| **濒死求桃（★点名项）** | `EVT_DYING`(8) → 逐个 `RESPOND_TAO_*` → `RECOVER` 或 `DEATH` | ① 全屏边缘**单个**暗红矩形低 `opacity` + 濒死座位朱红呼吸描边；② 中央「**X 号位濒死 · 求桃**」书法字 + **单个**圆角矩形 `opacity` 脉动；③ 每个被询问者一条金色求桃指示线（10.3.4）；④ 出【桃】→ 桃沿线飞入濒死座位 + 血条回格 + `+1` 飘字；⑤ 全员放弃 → 桃形矩形 `opacity→0` → 接 `DeathFx`。**不显示求桃顺序表**（8.11.5） |
| **阵亡 / 身份亮明** | `EVT_DEATH`(9) | 座位 `opacity→0.55` + 「阵亡」暗色浮现 + 身份徽章翻牌亮明（`Rotation` 绕 Y 轴，240ms，见 3.7.1）+ 奖惩两步连播 |
| **判定（乐/电/兵/八卦）** | `EVT_JUDGE`(10) | 判定区牌翻牌（`Rotation` 绕 Y 轴 180°，见 3.7.1）→ ✓/✗（U+2713/U+2717）→ 成功绿 `opacity` 提亮、失败灰化；改判时叠「被【鬼才】改判」金角标 |
| **AOE（南蛮/万箭/桃园/五谷）** | `EVT_CARD_USE` + 连续 `EVT_ASK_ANSWERED` | 卡名横幅 + 结算队列逐个点亮（8.11.6）+ 每目标一条分叉指示线（10.3.4） |

#### 3.7.3 其它高频特效（同样零图片、零 Shader）

| 场景 | 特效 |
|---|---|
| 伤害 | `−N` 血红飘字（`y` 上浮 + `opacity→0`）+ 目标座位矩形闪烁；火/雷属性（S10）换 `fx.*` 色相 |
| 回复 | `+N` 翠绿飘字 |
| 技能发动 | 技能中文名金色 `opacity/scale` 浮现 + 来源→目标指示线（静态路径 + `opacity` 生长）+ `costs[]` 消耗牌展示 |
| 判定 | 翻牌 + ✓/✗ 字体字符 + `opacity` 成败反馈 |
| 阵亡 | `opacity→0.55` +「阵亡」浮现 + 身份徽章翻转 |
| 濒死 | 边缘暗红矩形 + 座位描边 `opacity` 呼吸 |
| AOE | 卡名横幅 + 队列逐个 `opacity` 点亮 |
| 回合开始 | **本人**：顶部「**你的回合 · 出牌阶段**」书法字 `opacity/scale` 入场 + `TurnRing` 脉冲 + 按钮组转可用 + 用户区/中央区计时条启动；**他人**：对应座位 `SeatTurnStrip` 的阶段文字带光效点亮（`PhaseGlowLabel`）+ 倒计时条开始收缩 + 座位脉冲（8.2.4）；不再用「他人只显小字」的弱化表现 |
| 牌飞行 / 摸弃 / 拿牌 | `CardFlyAnim`：牌背 `Rectangle` 沿**两段线性** `x/y` 飞牌（摸 200ms / 弃 240ms / 顺手牵羊 320ms），`reason` 驱动方向与文案 |

**强制约束**：① 所有特效层 `enabled:false`（不吃鼠标事件）；② `SgsTheme.reduceMotion` 开启时**直接跳终态**（连属性动画都不跑），只保留文字与颜色；③ 单帧并发特效 ≤3 组；④ 特效总时长 ≤600ms（AOE 队列与濒死求桃序列除外，但每步 ≤400ms），**不得阻塞玩家操作**；⑤ 音频由 `SgsAudio` 消费同一条 `evt → audioId` 映射，与动画同队列串行；⑥ **全部零位图**，只用 `FontFx` / `Rectangle` / `Text` / 静态 `LinearGradient` 自绘（3.6 / 3.8.8）。

#### 3.7.4 动画性能红线（★一律不用资源，性能优先）

**A. 禁止清单（静态检查命中即 FAIL）**

| 禁止 | 原因 |
|---|---|
| `Item.layer.enabled = true` 搭配 `Glow` / `DropShadow` / `Blur` / `ShaderEffect` / `OpacityMask` | 每层额外 FBO + 每帧纹理重绘，8 人局并发时掉帧最明显 |
| `Repeater` 动态粒子（>6 个 Item）、`PathAnimation`、`Canvas` 每帧重绘、`Shape` 复杂路径逐帧动画 | 逐帧 JS / 场景图重建 |
| 位图序列帧、SVG 动画、逐帧 JS 计算、`Behavior` 绑定抖动、`Image` 动画 | 资源依赖与 binding 抖动 |
| 屏幕震动、全屏多层渐变动画、`opacityMask` + `LinearGradient` 叠加 | 大面积 overdraw |
| 任何 `#RRGGBB` 字面量写在动效组件里 | 破坏主题单一来源（3.8.7） |

> ★**「Behavior 绑定抖动」的准确口径（2026-11-15 复审，D3-8）**：禁止的是把**窗口 / 父容器尺寸重绑定**当动画播放（例如 `SgsDrawer` 开合曾因 `sideW` 重算被播一遍 240ms 残影，已改 `states/transitions`，V3-20e 回归锁）。控件自身的**状态过渡** `Behavior on opacity / scale / color / x / y / width`（hover 上浮、开关滑块、倒计时条收缩）属允许白名单，V3-23 静态清单不检查 `Behavior` 关键字；3.8.5「禁用 Behavior-on-binding 几何动画」仅指前者。

**B. 允许白名单**：`NumberAnimation` / `SequentialAnimation` / `ParallelAnimation` 只作用于 `x / y / scale / opacity / rotation / color / border.color`；静态 `LinearGradient`（不动画）；`Text.style: Outline`；单个 `Rectangle` / `Text` Item；动效层 `enabled:false` + 独立 `z` 分层。
★**阶段文字光效的合规实现**（官方炫酷效果的自绘等价实现）：`PhaseGlowLabel` = `Text.style: Outline` 双层描边 + 2 层半透明矩形 `opacity` 呼吸 + 阶段切换时一次 240ms 冲击缩放；**全部落在允许白名单内**，不得改用 `Glow`/`DropShadow`/`Blur`/`ShaderEffect`。视觉靠大号书法字 + 官方语义色 + 双层描边撑住，常驻不循环动画以省性能。

**C. 性能预算**

| 项 | 限值 | 验收 |
|---|---|---|
| 单组动画时长 | ≤600ms（濒死求桃每步 ≤400ms） | V3-23 |
| 单帧并发动画组 | ≤3 | V3-23 |
| 8 人局 + 20 张手牌 + AOE + Ask 弹出叠加态 | ≥55fps（桌面基准机） | V10-22 |
| 新增 Item 数 / 每组动效 | ≤6 | V3-24 |
| `reduceMotion` | 零动画、直接终态 | V3-24 |
| 事件队列 | 上限 32，超出丢最旧；动画不阻塞 Ask | V10-5 |

**D. 视觉等价保证（"性能优先但不能差太多"）**：① 字效仍是中央区 1/3 高的大号书法字 + 官方语义色（`SgsTheme.fx.*`，与主题包同一份 JSON）；② 牌飞行用两段线性 `x/y` 近似贝塞尔，指示线用静态 `Shape` 路径 + `opacity` 生长（不每帧重算路径）；③ 光效 = 2 层矩形 `opacity` 呼吸，冲击波 = 单环 `scale+opacity`，碎散 = 整块覆盖层淡出；④ 所有 `fx.*` 颜色随主题包一起换（3.8.7），换肤不改任何动效代码。

**E. 验收**：V3-23（静态：禁用法命中 0）、V3-24（动态：预算与 `reduceMotion`）、V10-22（8 人局帧率）。

### 3.8 视觉风格规范（卡牌游戏质感 · 炫酷而不喧宾夺主）

**设计定位**：深色战场 + 中式古典 + 卡牌金属质感。核心原则——**动效服务于信息传达**（谁对谁做了什么一眼可见），而非装饰；任何动效不得遮挡手牌、不得阻塞点击（见 V10-5）。

#### 3.8.1 配色体系（`SgsTheme.color.*` · 游卡《三国杀 Online》十周年标准）

**设计定位**：官方十周年 / OL 互通版是**暖褐做旧纸 + 古铜哑金 + 朱砂点缀 + 米黄字**的国风体系——全屏水墨武将 / 山水场景做底，暗棕面板承载信息，古铜回纹金框收边，朱砂用于主操作与状态字，**绿点仅表示在线**；宣纸米白的卡牌是画面中唯一高亮面。本文按此定稿 `default.json`，**全站统一**（服务器选择、登录、注册、首页、模式大厅、房间、对局桌面、结算、通用页），不再分两套底色。

> ★官方未公开标准色号，下表为按官方「游戏大区选择 / 房间列表 / 主界面」界面归纳的**实现色板**；全部色值只存在于主题包一个文件，整体替换不需要改程序（3.8.7）。

| 层级 | 语义令牌 | 默认色值 | 用途 |
|---|---|---|---|
| 全屏底 | `color.bg.base` / `color.bg.base2` | 深棕褐 `#241A12` → 暖褐 `#3D2C1C` 渐变（`InkScene.qml` 自绘，非贴图） | 登录链 / 首页 / 模式大厅 / 房间 / 结算全屏底 |
| 对局桌面 | `color.bg.table` | 更深暖棕 `#2A1E14` | `GamePage` 桌面，保证手牌（宣纸米白）对比度 |
| 面板 / 卡片 | `color.bg.panel` / `color.bg.control` | 暗棕 `#3A2A1C` / `#4A3626` | 金框面板内底 / 输入框、次级控件、表格行 |
| 卡牌面 | `color.card.paper` | 宣纸米白 `#F2E8D5` | **唯一高亮面**：手牌、卡牌占位、装备行底 |
| 文字 | `color.text.main` / `color.text.dim` / `color.ink.main` | 米黄 `#E8D9BC` / `#BDA98A` / 墨褐 `#2B2118` | 正文 / 次文 / 牌面牌名 |
| 文字级强调色 | `color.text.danger` / `color.text.gold` | 浅朱砂 `#F08A7C` / 浅金 `#E2C266` | **只用于文字**：错误提示 / 危险操作字 / 金色小标题。`cinnabar`（2.6:1）、`semantic.danger`（3.1:1）、`gold`（3.9:1 于 `bg.control`）作字色达不到对比度红线，一律不得直接当 `Text.color` 用，改走本行两个令牌（色相不变、只提亮度） |
| 金 | `color.gold` / `color.gold.bright` / `color.gold.dim` | 古铜哑金 `#B8912F` / 亮金 `#D4AF37` / 暗金 `#7A5F22` | 主描边与按钮 / 选中、主公、高亮 / 细线、回纹 |
| 朱砂 | `color.cinnabar` / `color.cinnabar.light` | 朱砂 `#A8322A` / `#C0392B` | 主按钮渐变起点、房间「等待中」状态字、印章标签、危险操作 |
| 竹青（点缀） | `color.bamboo` | `#2F4F4F` | 少量分隔线、公告底纹，禁止大面积铺色 |
| **主按钮** | `color.action.primary` / `color.action.secondary` | 朱砂→古铜金 `LinearGradient` 自绘 / `bg.control` + `gold.dim` 边 | **全站主操作一律用金/朱砂，禁止绿色主按钮** |
| 语义色 | `color.semantic.success` / `warning` / `danger` / `disabled` / `highlight` | 成功 `#4CAF50`、警告 `#D98E04`、危险 `#C0392B`、禁用 `#6B5B48`、可选高亮 `#E8C55A` | 成功语义、倒计时分段、危险/返回、禁用、合法目标 |
| 在线状态 | `color.semantic.online` | 绿 `#4CAF50` | **仅**服务器列表与房间列表的在线绿点（对标官方大区绿点） |
| **势力色**（官方） | `color.kingdom.wei/shu/wu/qun/jin/shen` | **魏 蓝 `#2E6FB7`**、**蜀 红 `#C0392B`**、**吴 绿 `#2E8B57`**、**群 黄灰 `#B7950B`/`#9E9E9E`**、晋（预留）紫 `#7D3C98`、神（预留）金 `#D4AF37` | 仅武将框描边 + 势力字底色，禁止大面积铺色 |
| 身份色 | `color.role.lord/loyal/rebel/renegade/unknown` | 主公金 `#D4AF37`、忠臣绿 `#4CAF50`、反贼朱红 `#C0392B`、内奸靛蓝 `#5C6BC0`、未知灰 `#78909C` | 徽章底色 + 座位描边细线 |
| 排行榜名次徽（6.4） | `color.rank.silver` / `color.rank.bronze` | 银 `#C9CDD4` / 铜 `#B87333`（第 1 名复用 `color.gold.bright`） | **只给前 3 名徽章底色**，三值必须互不相同。★不得借用身份色 / 势力色代替：`color.role.lord` 恰与 `gold.bright` 同值 `#D4AF37`，第 3 名借它就会出现「第 1 名与第 3 名同色、第 2 名米黄读不出银」的假三色（2026-11-14 修正） |
| 卡牌类型色 | `color.cardType.basic/trick/delay/equip` | 基本 `#8D6E63`、锦囊 `#5C6BC0`、延时锦囊 `#3949AB`、装备 `#6D4C41` | 卡框顶栏 + 类型小标签 |
| 花色 | `color.suit.black` / `color.suit.red` | 黑桃/梅花 `#212121`、红桃/方片 `#C62828` | 花色符号与点数 |
| 伤害属性（军争预留） | `color.damage.normal/fire/thunder` | 普通 `#C0392B`、火 `#FF6F00`、雷 `#7E57C2` | 伤害飘字与光效色相 |
| 勾玉血槽 | `color.hp.full` / `color.hp.empty` | 实心 `#C0392B` / 空心 `#4A3A2A` | `HpBar`（8.2.1 / 8.2.2） |
| 剪影 / 墨 | `color.ink.silhouette` / `color.ink.main` | `#3A3028` / `#2B2118` | 3.5 武将占位人形、牌面文字 |
| 叠层 | `color.overlay.dark` / `color.overlay.mask` | 深棕黑 `#1A1208` @ `80%` / @ `55%` | 顶部/底部信息带、Ask 压暗 |

**对比度红线**：正文文本与底色对比度 ≥ 4.5:1；手牌牌名、血量数字、倒计时数字为**最高优先级可读性**元素，禁止在其上加半透明遮罩。QML 任何位置禁止写 `#RRGGBB` 字面量（V3-3），一律 `SgsTheme.color.*`。

**字号红线**：字号只取 `SgsTheme.font.*` 令牌（2026-11-15 起为**十个**：原八个 + `font.micro` / `font.decor`），**禁止**在 QML 里对令牌再乘系数（`SgsTheme.font.caption * 0.7` 会把 14sp 压到 9.8sp，低于 11sp 可读下限）。几何受限的微型角标（装备槽、技能角标、牌面顶栏、座位阶段小字）统一取 `SgsTheme.font.micro`（默认 11sp，下限 11sp）；背景装饰书法大字取 `SgsTheme.font.decor`（默认 180sp）。二者都是主题包令牌，随换肤同步变化，QML 零乘系数。★几何尺寸用字号作比例单位（`height: SgsTheme.font.body * 2.8`）**不属于**「字号乘系数」禁令范围——它算的是长度，不是 `font.pixelSize`。

**★令牌命名约定（单一来源）**：主题包只定义上表**全名**；`SgsTheme` 在运行时把常用短名映射到同一个值，不重复定义色值：

| 短名（QML 可用） | 等价全名 |
|---|---|
| `color.danger` / `color.success` / `color.warning` / `color.disabled` / `color.highlight` | `color.semantic.*` |
| `color.gold` / `color.gold.dim` / `color.cinnabar` / `color.bamboo` / `color.hp.full` / `color.hp.empty` | 同名（主题包已定义） |

3.8.5 样式令牌表、3.8.6 页面矩阵、4.5.5 与各章控件描述中的短名一律按本表解释；**一个色值在主题包里只有一处定义**。

#### 3.8.2 卡牌视觉（`CardFrame` 自绘，非图片时的完整形态）

| 元素 | 表现 |
|---|---|
| 外形 | 圆角矩形（半径随尺寸缩放）+ 1.5px 金描边 + 内阴影 + **官方卡牌背景**（羊皮纸米白底 + 细回纹，全部自绘） |
| 顶部条 | 类型色实底，左端花色符号（♠♥♣♦ 字形）、右端点数（A/2…K） |
| 中部 | **牌名（`nameCn`）大字居中靠上**（2–4 字竖排或横排自适应，★缺图兜底时同样按此位置，见 3.5）；下方小字类型名 |
| 底部 | 武器额外一行"范围 N"；装备额外一行类型名 |
| 状态 | 可选中：金边呼吸光晕 + 轻微上浮；不可选：整体降饱和至 55% + 置灰；已选中：上浮 12px + 缩放 1.06 + 外发光 |
| 背面 | **自绘**（★牌背不具特征性，不占图片配额）：`CardBack.qml` — `Rectangle` + `LinearGradient`（暗红→深棕）+ 金色回纹（`Repeater` 排布的细 `Rectangle` 斜纹）+ 居中金色徽记字。**零图片** |

#### 3.8.3 动效规范（时长统一由 `SgsTheme.anim.*` 提供）

| 动效 | 时长 | 曲线 |
|---|---|---|
| 卡牌选中/取消 | 120 ms | `Ease.OutQuad` |
| 座位高亮转移（回合切换） | 240 ms | `Ease.InOutQuad` |
| 伤害飘字 / 治疗飘字 | 600 ms（含 200ms 停留） | `Ease.OutCubic` |
| 判定翻牌 | 320 ms | `Ease.OutBack` |
| 摸牌飞行（牌堆 → 手牌） | 280 ms | `Ease.OutQuad` |
| 出牌飞行（手牌 → 中央 → 目标） | 420 ms（两段） | `Ease.InOutQuad` |
| Toast 进出 | 180 / 220 ms | — |
| 倒计时条 | 线性（按 ms 比例） | — |

**强制约束**：① 所有动效层 `enabled: false`（不吃鼠标事件，V10-5）；② 提供"减少动效"设置项（`SgsTheme.reduceMotion`），开启后所有时长归零、只保留状态变化；③ 单帧同时进行的动效不超过 3 组（8 人局性能保护）。

#### 3.8.4 信息层级（一屏内优先级排序）

1. **最高**：当前 Ask 面板 + 倒计时条（永远置顶、居中偏下、带背景压暗遮罩）
2. **高**：本人手牌区、本人血条/身份/装备
3. **中**：当前回合座位高亮、最近一次事件表现（中央区）
4. **低**：其他座位详情、牌局信息（第 N 轮 / 阶段 / 牌堆 `—`）、战报滚动
5. **最低**：聊天区（**右侧常驻**，见 5.5）、设置等（可折叠）

**布局黄金约束**：**中央表演区不得被任何常驻面板覆盖**（出牌/判定/拼点的"谁对谁做了什么"都在这里演）；手牌区高度恒定（不随张数变化），张数多时横向滚动 + 两端渐隐。

#### 3.8.5 样式令牌表（与 3.1 / 3.8 单一来源对齐）

**QML 任何位置禁止写字面量颜色 / 字号 / 圆角**（V3-3）；下表只登记**语义令牌名与状态**，具体色值见 3.8.1；表内短名按 3.8.1 的别名约定解释，不产生第二份色值定义。

> ★**圆角令牌（2026-11-15 补齐，D3-1）**：表内出现的「0 / 1 / 2」是 `SgsTheme.radius.none` / `radius.hair` / `radius.tiny` 的简写，**不是允许的字面量**；`default.json` 的 `radius` 段现有 `none=0 / hair=1 / tiny=2 / sm=4 / md=8 / pill=999` 六值，QML 一律引用令牌。
>
> ★**间距令牌（2026-11-16 行业化调档）**：`size` 段的 `gapXs / gapSm / gapMd / gapLg / gapXl` 由 `2/4/8/12/20` 调整为 **`4/8/12/16/24`**（行业标准 4pt 栅格），控件由此获得呼吸空间；凡文档旧版写「gapSm(4dp)」等具体 dp 值处，以本档位表为准（gapSm=8dp、gapMd=12dp、gapLg=16dp、gapXl=24dp）。

| 控件 | 背景 | 描边 | 文字 | 圆角 | 字号 | 状态变化 |
|---|---|---|---|---|---|---|
| `MenuBar` | `color.bg.panel` | 底部 1dp `color.gold` | `font.body` | 0 | 12sp | 右侧按钮组一律 `GiltIconButton`（统一 `SgsTheme.size("iconBtn")` = 32dp）；返回为线性 chevron 图标，危险语义由二次确认承担 |
| `MarqueeBar` | `color.bg.panel`（`flat: true` 时**不画底板与外框**，直接贴父容器） | 1dp `color.gold.dim`（flat 时无边框） | `font.body` | `radius.sm` | 12sp | 有新推送（0x1023）→ 右端朱砂红点；正文**每轮都从可视区右缘外进入**，按 `speedPxS`（主题 `anim.marqueeSpeed` 默认 90dp/s，服务端可覆盖）匀速左移，直到完全移出左缘——**不做「先在左端停留再滚」**；**满 `repeatCount`（服务端可覆盖，缺省 3）轮后整条收起**（`visible=false`、高度归零，版面等同无横幅）；`duration_ms` 到点由客户端强制清除；`text` 为空不显示、不占位、不兜底（页面不得填静态欢迎语冒充公告）；**只认 0x1023 服务端定时推送，不随客户端启动补发**；`reduceMotion` 开启时改为静止显示 |
| `PlaqueTitle` 牌匾 | `color.bg.panel` | 1dp `color.gold` + 云纹 | `font.calligraphy` 金 | `radius.sm` | 20sp | 换主题只换色 |
| `GiltFrame` 金框 | `color.bg.panel` | 外 2dp `color.gold` + 内 1dp `color.gold.dim` | — | `radius.sm` | — | 四角角花自绘（3.8.8） |
| `SealTag` 印章 | `color.cinnabar` | 1dp `color.gold` | `font.caption` 米黄竖排 | 2 | 11sp | 限时玩法可加呼吸 |
| `GiltButton` 主按钮 | `color.action.primary`（朱砂→金渐变） | 1dp `color.gold`，**hover → 2dp `color.gold.bright`** | `font.button` 米黄 | `radius.sm` | 13sp | 禁用 → `color.disabled`；**hover 亮层 0.16 + 描边加亮加粗**（120ms 属性动画）；**按下：亮层让位给 inkMain 压暗 12%（80ms）+ 文字下沉 1dp（`Translate`，80ms）**，禁 scale 动画（V8-34），尺寸与命中区恒定（2026-11-16 行业化按下质感） |
| 次按钮 | `color.action.secondary` | 1dp `color.gold.dim`，**hover → 2dp `color.gold.bright`** | `font.button` | `radius.sm` | 13sp | 托管中 → `color.semantic.warning`；★**次按钮同样必须有可见 hover**（旧版只有主按钮有顶部高光，用户实测「右下角按钮没有 hover」） |
| `GiltIconButton` 图标按钮 | `color.bg.panel` 圆形 | 双线金边（外 2dp `gold` 0.7→1.0 / 内 1dp `gold.dim`） | 无文字 | 圆形 | — | ★#190（2026-11-16 第五轮，凌驾旧规）：hover **禁止上浮**（菜单栏贴窗口顶会撞顶），反馈 = **金边加亮**（0.7→1.0，120ms）+ 指针形状；**必须有文字提示**：`SgsTooltip` 挂 `window.contentItem` 顶层（z=60，不被父级 `clip` 裁切）+ 300ms 悬停延迟；可访问性名称走 `Accessible.name`；按下明度 −8%、尺寸不变；选中 2dp `gold.bright` + 底部 3dp 朱砂条；**菜单栏/页头按钮一律本控件、无文字**（各页「返回/刷新/皮肤」等均图标化，语义靠 tooltip）；★**2026-11-22 全站统一尺寸**：`size: SgsTheme.size("iconBtn")`（默认 32dp），各页禁止各行其是；`back` 图标为 1.8dp 圆头线性 chevron（行业标准 arrow-left），弃用旧式粗箭头；tooltip 用命令式 `attachOverlay()` 挂 `Window.contentItem`（`Component.onCompleted` / `onWindowChanged` / `onShownChanged` 三处调用），修复声明式 `parent` 构造期为 null 导致提示框跑到左上角 |
| 危险按钮（返回/逃跑） | `color.danger` | 1dp `color.danger` | `font.button` 米黄 | `radius.sm` | 13sp | 二次确认模态（z=50） |
| `IdentityStrip` 标签 | `color.role.*` | 1dp `color.gold.dim` | `font.caption` 米黄 | `radius.sm` | 11sp | 未知 → `color.role.unknown` |
| `SeatUnit` 卡框 | `color.bg.panel` + 武将图 | 1dp `color.gold.dim`；主公 2dp `color.gold.bright` | — | `radius.md` | — | 当前回合 `TurnRing` 发光；合法目标 `color.highlight` 呼吸；阵亡降饱和 55% |
| 顶部横幅 / 底部信息带 | `color.overlay.dark` | 1dp `color.gold.dim` | `font.caption` | 0 | 11–12sp | 濒死 → `color.danger` 呼吸描边 |
| `HpBar` 勾玉 | `color.hp.full` / `color.hp.empty` | 1dp `color.gold.dim` | — | 菱形自绘 | — | `hp` 减少 240ms 过渡 |
| `EquipRow` / `JudgeMark` | `color.bg.control` | 槽位类型色 1dp | `font.caption` | `radius.sm` | 11sp | 空槽虚线 + 降饱和 |
| `SkillChip` | `color.bg.control` | 类型徽章色（3.2 / 8.10.3） | `font.caption` | `radius.pill` | 11sp | 锁定技加深；主公技金描边；获得的技能虚线 |
| 手牌 `CardFrame` | `color.card.paper` | 1.5dp `color.gold` | `font.card` 墨褐 | 随尺寸缩放 | — | 可选中金边呼吸；不可选降饱和 55%；已选中上浮 12dp + 外发光（3.8.2） |
| 聊天 / 记录框 | `color.bg.panel` | 1dp `color.gold.dim` | `font.body` | `radius.sm` | 12sp | `BattleLog` 左侧 3dp 类型色条；Tab 未读红点 |
| 房间列表行 | `color.bg.control` | 选中 2dp `color.gold.bright` | `font.body`；状态 `color.cinnabar.light` | `radius.sm` | 12sp | 在线绿点 `color.semantic.online` |
| `stage` / Ask 浮层 | `color.overlay.dark` | 1dp `color.gold` | `font.title` | `radius.md` | 14sp | 压暗遮罩只覆盖中央区 |
| **操作按钮组**（确定/取消/结束，**按需出现**） | `GiltButton` 朱砂→金渐变 / 次按钮 `action.secondary` / 结束 `gold.bright` 描边 | 2dp `color.gold`（结束 2dp `gold.bright`） | `font.button` 米黄 | `radius.md` | 14sp | ★**十周年最新方式：非常住**，仅按 8.8.2 显隐表创建需要的按钮；不用的不创建、不占位；禁用降饱和 55%；**按下不缩图标、命中区恒定**（8.8.2 / V8-34） |
| `PromptStrip` / `PhaseTag` / `CountdownBar` / `JudgeChips` | 半透 `bg.panel` + `PhaseTag` 阶段色底（4.5.5） | 1dp `gold.dim`；`PhaseTag` 2dp `gold.bright` | `font.title` 书法金字（提示文字）/ `font.body`（判定 chips） | `radius.sm` | 14sp / 11sp | 仅本人回合 / 本人 Ask 时显；阶段色走 `color.phase.*`；判定图标在 `PhaseTag` 右侧；倒计时条 6dp、<25% 转 `danger` |
| **出牌指示线** `TargetLine` | 透明 | 朱砂 `cinnabar.light` 实线 3dp + 金 `gold` 内芯 1dp；草稿态虚线 | — | 箭头自绘 | — | 多目标分叉、命中后 240ms 消散（10.3.4） |
| 回合出牌计时条 `PlayTimerBar` | `bg.control` | 1dp `gold.dim` | — | `radius.sm` | — | 随 `timeout_ms` 收缩，<25% 转 `danger`（8.6.1） |
| 滚动条（战报/聊天/手牌/列表） | 轨道 `bg.control`；滑块 `gold.dim` | 1dp `gold.dim` | — | `radius.pill` | — | 宽 6dp；hover 加亮；`Flickable` 不显示原生箭头；两端渐隐自绘（8.5.1） |
| 复选框 / 单选 | `bg.control` | 1dp `gold.dim`；选中 `gold.bright` 勾（`✓` U+2713） | `font.body` | `radius.sm` | 12sp | 禁用降饱和 |
| `SgsTextField` 输入框 | `bg.control` | 1dp `gold.dim`；**hover → `gold`**；focused → 2dp `gold.bright`；invalid → `danger` | `font.body` | `radius.sm` | 13sp | ★2026-11-16 行业化：hover 边框升金 + 微亮层 0.06（`HoverHandler` 不吞点击）+ 边框色三级过渡；focus 金亮边（3.8.5 补登） |
| 下拉框（身份推测 / 主题 / 人数 / 出牌时长） | `bg.control` + `GiltFrame` 轻边 | 1dp `gold.dim`；展开面板 `bg.panel` + 2dp `gold` | `font.body` | `radius.sm` | 12sp | 选项行 hover 高亮；选中行金描边。**★弹层规则见下方「下拉弹层三条硬约束」** |
| 开关（音量 / 录像 / 减少动效） | 轨 `bg.control` / 开 `gold` | 1dp `gold.dim` | — | `radius.pill` | — | 滑动 120ms（3.8.3） |
| Tab 页（房间/世界） | `bg.panel` | 选中下方 2dp `gold` 下划线 | 选中米黄 / 未选 `text.dim` | 0 | 12sp | 未读 `danger` 红点（5.5.3） |
| Tooltip（技能 / 卡牌描述 / **武将详情**） | `bg.panel` + `GiltFrame` | 1dp `gold` | `font.body` 米黄 / 标题 `font.title` 金 | `radius.md` | 12sp | 单技能 / 卡牌描述最大宽 `0.42·centerW`；`HeroDetailCard`（8.2.5）最大宽 `0.30·centerW`、最大高 `0.46·centerH`，自动换行、越界翻转；**定位必须命令式**（`reposition()` 用**当前 parent** 的 `mapToItem` 重算并钳制），禁止用声明式 `x/y` 绑定——运行期重挂 parent 时会拿到旧坐标系，实测会把提示甩到窗口左侧；无数据只显牌名 + 花色点数（G-13）或武将名 + 势力（G-12） |
| 聊天弹窗（模式大厅世界聊天） | `bg.panel` | 1dp `gold.dim` | `font.body` | `radius.md` | 12sp | 自下向上弹出 180ms（位移 + `opacity`，**禁用 Behavior-on-binding 几何动画**）；右上角向下箭头收起；不覆盖 tab 控件与操作行（4.5.3 B） |
| 加载 / 连接中 | `bg.panel` | 1dp `gold.dim` | `font.caption` | `radius.sm` | 11sp | 自绘旋转金环（非位图 spinner）+ 按钮转圈且禁用 |

动效时长统一取 `SgsTheme.anim.*`（3.8.3），动效层 `enabled:false`；`reduceMotion` 开启时全部归零，几何不变。

**★下拉弹层三条硬约束（`controls/SgsComboBox.qml`；2026-11-15 用户实测「选择人数时下拉选项看不清」后定稿）**

1. **弹层必须提升到顶层，不能是本组件子项**。根因有两条且会并发：① 下拉框常放在 `GiltFrame.clipContent:true` 或 `Flickable` 里，`clip` 会连子项弹层一起裁掉；② QML 的 `z` 只在**同父项**内比较，弹层作为兄弟被同 `Column` 的后续控件正常覆盖。实现：`overlayComp.createObject(Window.window.contentItem, ...)` 创建全屏遮罩层，`layer.z = 90`（高于 `DialogLayer` z=50 / `ToastLayer` z=40），面板作为该层的子项；组件销毁 / `visible=false` / 窗口 `width`/`height` 变化时一律 `closePopup()`。
2. **定位用窗口坐标，不用父坐标**：`root.mapToItem(null, 0, 0)` 取 `(x, y)`；默认向下展开，若 `y + 本高 + 间隙 + 面板高 > Window.height` 且上方空间足够则**向上展开**（面板自带 `openUp` 让阴影方向翻转），两种方向都夹在窗口内。
3. **文案不许硬切**：收起态文本用 `anchors.left/right + elide: Text.ElideRight`（**不设显式 `width` 的 `Text` 永不触发 `elide`**，会被长选项撑破）；选项行同样限宽 + `elide`。列表超过可视高度时滚动，且**打开时自动滚到当前选中项**。

#### 3.8.6 页面级配色与控件样式矩阵（★逐页明确规定）

> 本节是**所有页面背景色、控件颜色、控件样式的唯一规定**；4.5 只描述结构，不再另写颜色。表中默认色值来自 `default.json`，换主题包后整表同步变化，**几何与结构不变**；为紧凑起见，表内色名省略 `color.` 前缀（如 `bg.panel` 即 `SgsTheme.color.bg.panel`），短名按 3.8.1 的别名约定解释。所有值一律通过 `SgsTheme.color.*` / `SgsTheme.font.*` / `SgsTheme.radius.*` 取用。

| 页面 / 分区 | 背景 | 面板 / 卡片 | 主控件 | 文字 | 描边 / 圆角 | 状态与强调 |
|---|---|---|---|---|---|---|
| **全局根 `ApplicationWindow`** | `bg.base→bg.base2` 暖褐渐变 `#241A12→#3D2C1C` + `InkScene` 水墨 | — | — | `font.body` 米黄 `#E8D9BC` | — | 切换主题时整页立即重绘 |
| `ServerSelectPage` 服务器选择 | `InkScene` 全屏水墨 + `bg.base` | `GiltFrame` 居中牌匾 `bg.panel #3A2A1C`；服务器行 `bg.control #4A3626` | `GiltButton`「进入游戏」朱砂→金；输入框 `bg.control` | 标题 `font.calligraphy` 金 `#B8912F`；正文米黄 | 外 2dp `gold`/内 1dp `gold.dim`、四角角花、`radius.sm` | 在线绿点 `semantic.online`；选中行 2dp `gold.bright`；连接中 `disabled` |
| `LoginPage` 登录页 | 同 `InkScene`（换笔触，不换色系） | `GiltFrame` 居中卡 `bg.panel` | `GiltButton`「登录」；输入框 `bg.control`；文字链「注册新账号」金 | 同上 | 同上 | 版本不匹配 → 模态 `overlay.dark` 阻断；当前服务器显示名用 `text.dim` |
| `RegisterPage` 注册页 | 同 `LoginPage` | `GiltFrame` 居中卡 `bg.panel`，牌匾「创建账号」 | `GiltButton`「注册并登录」；次按钮「返回登录」 | 同上 | 同上 | 校验失败 `danger` 行内提示；昵称四类失败码逐条中文 |
| `ModeSelectPage` 首页（模式选择） | `InkScene` 全屏国风场景（自绘） | 个人中心卡 `bg.panel`；大类大按钮 `GiltFrame` 金框 + 卡内 `InkScene`；顶部横幅 `bg.panel` | 大类大按钮书法大类名 +「N 个场次」小字；右侧 5 枚 `SgsSideAction` 玉牌（朱砂竖签 + 圆形图标徽）；`SealTag` 印章 | 大类名 `font.title` 金；副标题 `text.dim` | 大按钮 `radius.sm` + 双线金边；hover 上浮金边增亮；玉牌 hover 右缘金线 | 公告未读小朱砂圆点；「未设置昵称」红点 |
| `ModeLobbyPage` 模式大厅 | `InkScene` 按模式换笔触 + `bg.base` | 居中「房间列表」`GiltFrame` 浮层 `bg.panel`；表头 `bg.control`；左侧 `SealTag` 竖排朱砂印章；`PasswordDialog` 同款金框 | 行内「加入」`GiltButton`；「旁观」`disabled`；右下「建立房间 / 快速加入 / 精确查询」`GiltButton`；右上「将池」打开只读牌池面板 | 表头 `font.calligraphy` 金；「等待中」`cinnabar.light`；「游戏中 / 已锁定」`text.dim`；正文米黄 | 金框外 2dp `gold`；选中行 2dp `gold.bright` + 外发光 | 在线绿点；加密锁徽 `gold.dim`、锁定徽 `danger`；刷新 `semantic.warning`；模式名书法大字 |
| `RoomPage` 房间页 | `bg.base` + `InkScene` 淡纹 | `RoomTitleBar`（与大厅同构：公告横幅 + 设置图标 + 「返回」按钮）+ 座位卡 `bg.panel`（8 人 **2 行 × 4 框**）；空位虚线 `gold.dim` + 半透明人形剪影；右栏两段（**只读「房间信息」卡**（含用将用牌）/ 聊天框），座位区与右栏间距 `gapXl` | 准备 / 开始 / 「返回」`GiltButton`（`primary:false`+`danger:true`）；房主操作 `gold` 描边；聊天 `[房间 / 世界]` tab 选中 `gold` 下划线 | 同上 | 1dp `gold.dim`、`radius.md` | 房主冠 `gold.bright`（`OwnerChanged(evt=7)` 后即时切换）；未就绪朱砂「未准备」；已准备头像区右下 `ReadySeal` 朱砂「准」印章；**同 IP 朱砂条叠在玩家图片之上**；临界未准备 2dp `danger` 红框；`PendingReadyBanner` 朱砂底 + 米黄书法字「剩余 M 秒后将被请离房间」（与金色全员就绪横幅互斥）；归零后该座位恢复空位卡、房间继续等待，房主场景推「N 号位接任房主」；`RoomDismiss(10)` 仅在框架自然解散（空房 / PREPARING 超时）时出现；`allow_chat=false` 隐藏输入行；★房间参数**创建后只读**（2026-11-16），无任何编辑控件 |
| `GamePage / MenuBar`（4.5.5） | `bg.panel #3A2A1C` | 横幅 `bg.panel` + 金细线 | ★#190 菜单栏纯图标：`GiltIconButton` settings / skin / back 三枚（hover `SgsTooltip` 文字提示：设置 / 皮肤 / 退出对局） | 无文字（tooltip 承担语义） | 底部 1dp `gold #B8912F`、0 圆角 | 新公告红点 `danger` |
| `GamePage / CenterArea` | 桌面 `bg.table #2A1E14` + 自绘暗纹 | 座位卡 `bg.panel` + 武将图；`stage` `overlay.dark` | `PhaseIndicator` 六段 `gold.dim`/当前段 `gold`；牌堆位自绘牌背 | 位次汉字 `font.title` 金；昵称/武将名米黄 `#E8D9BC` | 卡框 1dp `gold.dim`（主公 2dp `gold.bright`）、`radius.md` | 当前回合 `TurnRing` 发光；合法目标 `highlight #E8C55A` 呼吸；阵亡降饱和 55% |
| `GamePage / ChatArea` | `bg.panel` | 身份构成条 `role.*` 徽章；两框 `bg.panel` | Tab 选中 `gold` 下划线；输入行 `bg.control` | `font.body` 12sp；战报左侧 3dp 类型色条 | 1dp `gold.dim`、`radius.sm` | 未读红点 `danger`；`allow_chat=false` 输入行隐藏 |
| `GamePage / UserArea` | `bg.panel` 略亮一档 `#453222` | `EquipRail` / `HandArea` / `MyHeroFrame` / toolRow 各自 `bg.panel` | 手牌 `card.paper #F2E8D5` + 1.5dp `gold`；主按钮 `action.primary`；次按钮 `action.secondary`；托管中 `warning` | 牌名 `font.card` 墨褐 `#2B2118`；统计 `font.caption` | 装备行 1dp 类型色；`radius.sm` / 手牌随尺寸 | 选中牌上浮 12dp + 外发光；不可选降饱和 55% |
| `ResultPage` 结算页 | `bg.base` + `InkScene` | 逐座位卡 `bg.panel`；自己那行 `gold.bright` 描边 + 高亮底 | 胜负标题 `role.*` 阵营色 | `font.title` 金 / 身份中文名 | 1dp `gold.dim`、`radius.md` | 逃跑行 `danger` 文字 |
| `ReplayPage` 回放页 | 同 `CenterArea` | 复用对局全部组件 | 回放控制条 `bg.panel` | 同上 | 同上 | **默认静音**（不播 BGM / 台词） |
| `RankPage` / `AnnouncePage` | `bg.base` + `InkScene` | `bg.panel` 列表卡 | 名次徽章 `role.*`；公告条目 `bg.control` | 同上 | 1dp `gold.dim` | 禁止并列同名次 |
| `SettingsPage` / `ProfilePage` | `bg.base` + `InkScene` | **左侧一列分栏 tab（`SgsTabRail`）+ 右侧内容 `GiltFrame`**；tab 选中项 `bg.panel` + 左侧金竖条 | 开关 / 下拉 `bg.control`；主题预览卡显示当前配色 | 同上 | 1dp `gold.dim` | ★无心跳相关项（11.3）；改密只在设置「账号安全」 |
| `GamePage / 操作按钮组 · 指示线 · 动画层` | 透明（叠于 `bg.table`） | `GiltButton` 朱砂→金；`TargetLine` 朱砂+金双线；`FontFx` 文字光效 | 结束按钮 `gold.bright` 描边；倒计时条 `PlayTimerBar` `bg.control` | 按钮米黄；特效字金/朱砂/银/翠绿按牌类 | 2dp `gold`、`radius.md`；指示线 3dp | 按钮常驻不隐藏、禁用降饱和；按下不缩图标；`reduceMotion` 时只留文字（3.7 / 8.8.1 / 10.3.4） |
| `MatchPage` 匹配 AI / 竞技场占位 | `bg.base` + `InkScene` 全屏水墨（按场换笔触） | 居中 `GiltFrame` 牌匾 `bg.panel`；`MatchSeatChip` 座位胶囊 `bg.control`；环形进度 `bg.control` + 金弧 | 金弧进度 `gold.bright`；「取消匹配」`action.secondary`；「返回大厅」`GiltButton` | 牌匾标题 `font.calligraphy` 金；状态字 `font.title` 金；说明 `font.body` 米黄；等待计时 `text.dim` | 外 2dp `gold`、`radius.md`；胶囊 1dp `gold.dim`、`radius.pill` | AI 座位逐个点亮（暗→金）；竞技场 `comingSoon` 态显书法「敬请期待」+ 朱砂 `SealTag`「筹备中」+ 多行说明；不显排队计时、不显人数/积分输入；`reduceMotion` 直接终态 |
| `PveSetupDialog` 人机设置 | `overlay.dark 80%` + `bg.base` | `GiltFrame` 卡 `bg.panel` + 1dp `gold`；分组 `bg.control` | 人数 / 出牌时长下拉 `bg.control`；武将包 / 卡牌包 / 禁将多选格（复选 `3.8.5`）；点将单选武将格；`GiltButton`「保存」/ 次按钮「取消」 | 分组标题 `font.title` 金；条目 `font.body` 米黄；校验错误 `danger` 行内字 | 选中行 2dp `gold.bright`；`radius.sm` | ★**无积分 / 等级 / 准入类控件**（全站红线）；禁用后候选池不足显 `danger` 提示；hover 上浮 4dp、按下不缩尺寸 |
| `Toast` / `Dialog` / Ask 浮层（全局层 40/50/30） | `overlay.dark 80%` | `GiltFrame` 卡片 `bg.panel` + 1dp `gold` | 主按钮 `action.primary`、危险按钮 `danger` | `font.title` / `font.body` | `radius.md` | Ask 压暗遮罩 `overlay.mask 55%` 只覆盖中央区 |

**矩阵纪律**：① 上表未列出的控件一律继承所在分区的"面板 + 文字 + 描边"，不允许另造色值；② 状态色只允许 `success/warning/danger/disabled/highlight/online` 六种语义；③ 新增页面只需在矩阵加一行，不改代码结构；④ **主操作一律 `action.primary`（金/朱砂），`semantic.success` 绿不得用于主按钮**。

#### 3.8.7 主题包与换肤（改配色零代码改动）

**主题包文件**：`resources/theme/<name>.json`（UTF-8），结构为扁平语义令牌：

```json
{
  "name": "default",
  "version": 1,
  "color": {
    "bg.base": "#241A12", "bg.base2": "#3D2C1C", "bg.table": "#2A1E14",
    "bg.panel": "#3A2A1C", "bg.control": "#4A3626", "card.paper": "#F2E8D5",
    "text.main": "#E8D9BC", "text.dim": "#BDA98A", "ink.main": "#2B2118",
    "text.danger": "#F08A7C", "text.gold": "#E2C266",
    "gold": "#B8912F", "gold.bright": "#D4AF37", "gold.dim": "#7A5F22",
    "cinnabar": "#A8322A", "cinnabar.light": "#C0392B", "bamboo": "#2F4F4F",
    "action.primary.from": "#A8322A", "action.primary.to": "#B8912F",
    "kingdom.wei": "#2E6FB7", "kingdom.shu": "#C0392B", "kingdom.wu": "#2E8B57",
    "role.lord": "#D4AF37", "role.rebel": "#C0392B",
    "rank.silver": "#C9CDD4", "rank.bronze": "#B87333",
    "phase.prepare": "#8C7340", "phase.judge": "#4A6FA5", "phase.draw": "#4F7A52",
    "phase.play": "#A8322A", "phase.discard": "#B07D2B", "phase.end": "#7A6A55",
    "semantic.success": "#4CAF50", "semantic.online": "#4CAF50",
    "semantic.warning": "#D98E04", "semantic.danger": "#C0392B",
    "semantic.disabled": "#6B5B48", "semantic.highlight": "#E8C55A"
  },
  "font":  { "body": 16, "caption": 14, "card": 18, "title": 26, "button": 16,
             "calligraphy": 30, "huge": 60, "numeric": 18 },
  "radius":{ "sm": 4, "md": 8, "pill": 999 },
  "fx":    { "sha": "#C0392B", "shan": "#D8DEE4", "tao": "#4E9A51", "jiu": "#D98E04",
              "wuxie": "#D4AF37", "gold": "#B8912F", "judge": "#D4AF37",
              "dying": "#A8322A", "skill": "#E8C55A", "dim": "#6B5B48" },
  "anim":  { "cardSelect": 120, "turn": 240, "fly": 280 },
  "ratio": { "hero": 0.75, "card": 0.71264, "focusHero": 0.30, "focusCard": 0.50 }
}
```

| 环节 | 规定 |
|---|---|
| 加载 | `SgsTheme.loadTheme(name)` 读 JSON → 校验 `version` → 合并到 `default.json`（**缺字段按令牌逐个回落**，不是整包丢弃）→ 递增 `themeRevision` |
| 版本校验 | 本程序支持 `version == 1`。文件**缺** `version` 视为兼容（按 1 处理）；`version` 不是整数或**高于** 1 时，该包**整包忽略**、回落 `default.json` 并输出一条 `qWarning`，**不做半合并**（避免高版本包的语义差异污染当前界面） |
| QML 命名映射 | JSON 用点分全名（`"bg.panel"`、`"action.primary.from"`），QML 属性名**不能含点**，故 `SgsTheme` 做一次性点分→驼峰映射：`"bg.panel"` → `SgsTheme.color.bgPanel`、`"action.primary.from"` → `SgsTheme.color.actionPrimaryFrom`。映射是机械规则（去掉点、点后首字母大写），**不改变 JSON 侧写法**，方案书示例可原样粘贴 |
| 绑定 | QML 只写 `SgsTheme.color.xxx` / `SgsTheme.font.xxx` / `SgsTheme.radius.xxx`；`themeRevision` 变化触发全页重绘；所有 `Image.cache:false`，避免换肤后残留旧图 |
| 切换 | 设置页（11.3）下拉选择 → **即时生效**，不重启、不重建对局、不重发任何协议（A.6 第 14 项） |
| 改配色 | 美术/用户**只改一个 JSON 文件**（或新增 `<name>.json`），QML 与 C++ 零改动；`SGS_ART_DIR/theme/` 下的同名包优先 |
| 令牌全集 | 上方示例 JSON 为**精简示意**；`default.json` 实际含 `color` / `alpha` / `fx` / `font` / `radius` / `anim` / `ratio` / `size` / `ink` / `timing` 十段（后四段为第 4/7/8 章新增的几何与时序令牌，V3-25 要求 `--dump-theme` 全段可解析）。`font` 段另有 `micro` / `decor`，`radius` 段另有 `none` / `hair` / `tiny`（见 3.8.1 / 3.8.5） |
| 红线 | 主题包**只允许改色值 / `fx.*` / 字号 / 圆角 / 动效时长 / 比例**，不允许改几何公式、控件层级、资源路径；禁止在 QML 写任何 `#RRGGBB` 字面量（V3-3） |

**★确认：改主题配色只动一个文件，不需要到处找**

| 问题 | 结论 |
|---|---|
| 色值写在哪 | **只写在 `resources/theme/default.json` 一个文件**（替换主题时是 `<name>.json` 一个文件）。`SgsTheme.qml` 是**只读单例**，内部不内嵌任何色值，只把语义令牌映射到该 JSON |
| 页面 / 控件怎么取色 | 3.8.6 的 19 行页面矩阵、3.8.5 的全量控件表、3.8.8 的九个国风构件、3.7 的全部动画语义色（`fx.*`），**一律写 `SgsTheme.color.xxx` / `SgsTheme.fx.xxx`**，QML 与 C++ **零 `#RRGGBB` 字面量**（V3-3 静态检查） |
| 3.8.6 里出现的具体色值是什么 | 是**文档化的默认值说明**（用于验收比对），**不是代码常量**；实现时不得把这些值复制进 QML，只能引用令牌 |
| 改配色步骤 | ① 打开 `resources/theme/default.json` → 改 `color.*`（或新增 `<name>.json` 覆盖）→ ② 重启，或在设置页（11.3）切换主题包即时生效 → **完毕**。全站 19 行页面 / 分区、11 类控件、9 个构件、全部动画颜色同步变化，**QML 与 C++ 零改动、不重建对局、不重发协议** |
| 新增一套配色 | 复制 `default.json` 为 `<name>.json`，只改 `color.*`；设置页下拉自动出现该主题（目录扫描）；缺字段按令牌逐个回落 `default.json`（V3-10） |
| 动画颜色 | 统一走 `fx.*` 语义令牌（`fx.sha` 朱砂 / `fx.shan` 银 / `fx.tao` 翠绿 / `fx.gold` 金 / `fx.judge` / `fx.dying` 等，**全部定义在同一份 JSON 的 `fx` 段**），换肤时动画一起换，不需要改 3.7 / 10.3 |
| 唯一例外 | 主题 JSON 文件本身允许出现色值；`SGS_ART_DIR/theme/<name>.json` 同名包优先于内嵌包，仍是一个文件 |
| 红线 | 主题包只允许改色值 / 字号 / 圆角 / 动效时长 / 比例 / `fx.*`；**不允许**改几何公式、控件层级、资源路径；禁止在 QML 写任何色值字面量 |

> **改配色 = 改一个 JSON**：QML 与 C++ 零改动。

#### 3.8.8 官方国风构件（全部自绘 · 位图白名单不放宽）

★**位图白名单不放宽**：`resources/images/` 仍只允许 `heroes/**` 与 `cards/**` 两类（3.6）。官方的全屏手绘武将立绘 / 山水 / 动态壁纸在本工程以**程序自绘**近似，不引入第三类位图；用户不提供任何背景图时，界面照样完整可跑（3.5 / A.5.1）。

| 构件 | 官方形态 | 本工程自绘实现（零位图） | 使用页面 |
|---|---|---|---|
| 全屏场景底 | 水墨武将立绘 / 山水 / 动态壁纸 | `InkScene.qml`：多层 `LinearGradient`（`bg.base→bg.base2`）+ `Shape` 水墨笔触与山峦剪影 + 静态回纹笔触（直接落在 `Shape` 路径上，**不用 `Repeater` 逐项建树**）+ 静态书法字装饰；★全站背景一律**静态、不跑常驻动画**，动效只在事件触发时短时播放（3.7.4） | ServerSelect / Login / Register / ModeSelect / ModeLobby / Room / Result / Rank / Announce / Settings |
| 牌匾标题 | 「游戏大区选择」书法金字 + 双细金线托 | `PlaqueTitle.qml`：暗棕牌匾 + **上下双细金线 + 左右回纹角花**（`Shape` 方折线）+ `font.calligraphy/ title` 书法字族 + `gold` 描边 | 服务器选择 / 登录 / 注册 / 排行 / 设置 / 玩家资料 / 建房 / 竞技场占位 |
| 回纹金框 | 双线古铜边框 + 四角角花 | `GiltFrame.qml`：外 2dp `gold` + 内 1dp `gold.dim` + 四角 `CornerFlourish` 自绘 + 细回纹以**三条静态内衬线**等价实现（`Repeater` 静态模型数受 3.7.4 上限约束，回纹不做逐项建树） | 全站面板与模态 |
| 立体主按钮 | 金 / 朱砂渐变 + 高光 + 深底阴影 | `GiltButton.qml`：`LinearGradient`（`action.primary.from→to`）+ 1dp `gold` + 顶部 1dp 高光 + 底部内阴影；hover 明度 +10%；禁用 `semantic.disabled` 降饱和 | 全站主操作 |
| 在线绿点 | 大区 / 房间行右侧绿点 | 圆形 `Rectangle` + `semantic.online`，**仅此一处用绿** | ServerSelect 服务器行 / ModeLobby 房间行 |
| 状态字 | 朱红「等待中」 | `Text` 取 `cinnabar.light` | ModeLobby 房间列表 |
| 印章标签 | 左侧竖排红印章「推荐 / 限时玩法」 | `SealTag.qml`：`cinnabar` 实底竖排 + 米黄竖排字 + 1dp `gold` 边 | ModeSelect / ModeLobby |
| 选中行 | 金描边高亮 | 外 2dp `gold.bright` + 外发光 | ModeLobby 房间列表 / ServerSelect 服务器行 |
| 书法字族 | 魏碑 / 隶意标题 | `font.calligraphy`：`resources/fonts/` 可选内嵌；缺失回落系统中文字体 + 加粗 + 字距 +2（V11-6） | 全站牌匾与书法大字 |

**能力边界**：官方有而服务端主框架无对应能力的构件——商城 / 三国秀立绘与边框 / 皮肤收藏 / 活动运营图 / 战功展示 / 助手与信件 / 第三方登录图标——**不实现、不占位、不做禁用态**，统一登记在 4.5.2「能力边界」与 4.5.3「右上功能组」，避免做出点不动的假入口。

**红线**：① 上述构件全部为 QML `Shape` / `Rectangle` / `LinearGradient` / `Text`，不产生任何位图文件（V3-1）；② 颜色 / 字号 / 圆角一律走 `SgsTheme.*`；③ 换主题包时构件几何不变、只换色值；④ `InkScene` 的笔触路径与回纹密度属于几何参数，落在 `SgsTheme` 的 `ink.*` 令牌，不写死在页面里。

> ★**「九个构件」口径与静态 Repeater（2026-11-15 复审，D3-6/D3-7）**：九个指**九类视觉形态**，其中 6 类有独立 `.qml` 构件文件（表中前 6 行），「在线绿点 / 状态字 / 选中行」3 类是页面内联的 `Rectangle` / `Text` 效果，「书法字族」由 `font.calligraphy` + `font.bold` + `font.letterSpacing` 组合表达；V3-17 按此口径判 9 类齐备，而非要求 9 个文件。`InkScene` 的细回纹用 `Repeater { model: SgsTheme.ink.strokeCount }`（默认 5）生成**静态**细线，不跑动画、不逐帧重建，符合 3.7.4「`Repeater` 动态粒子 > 6 禁用」的上限；V3-23b 按「静态模型数 ≤ 6」判定。

### 3.9 音频资源与配音体系（配音、音效与软件兜底）

#### 3.9.1 定位与红线

- **配音是纯表现层**：由 `eventPushed` / 页面状态 / `currentAsk` 触发，不读 `state_`、不调 `Query`、不推演规则、不改协议、不需要服务端下发任何音频字段。
- **唯一播放入口**：`SgsAudioProvider`（QML 单例，注册在 `main.cpp`），QML 只调 `SgsAudio.play(id, group)` 与 `SgsAudio.stop(group)`；禁止在 QML 内直接创建 `SoundEffect` / `MediaPlayer`。
- **音频不阻塞游戏**：加载失败 / 设备缺失 / 静音时一律降级，不弹框、不卡事件队列、不影响 Ask 应答。
- **资源由用户提供，程序占位**：用户按 1.4 / 3.9.2 的命名放文件即可生效；不放也有默认音（3.9.4）。

#### 3.9.2 资源目录、命名与格式

| 通道 | 目录 | 命名 | 说明 |
|---|---|---|---|
| `BGM` | `resources/audio/bgm/` | `bgm_<场景>.ogg`，如 `bgm_connect` / `bgm_hall` / `bgm_room` / `bgm_game_identity` / `bgm_game_pve` / `bgm_victory` / `bgm_defeat` | 长音频，循环；同一时刻仅 1 路 |
| `SFX` | `resources/audio/sfx/` | `sfx_<域>_<动作>.ogg` | 短音效（≤1.5s），最多 3 路并发 |
| `VOICE` | `resources/audio/voice/<heroId>/` | `<heroId>__<clipId>_<nn>.ogg` | 武将台词；`clipId`：`skill_<skillId>` / `death` / `win` / `enter`；同 clip 多条时随机取一条 |
| 字幕 | `resources/audio/subtitles.json` | `{ "<audioId>": "中文台词" }` | 可选；缺失则不显示字幕 |

格式统一 44.1kHz，`.ogg` 优先、`.wav` 兼容；外部 `SGS_ART_DIR/audio/` 同结构优先。音频文件不属于位图，不受 3.6 位图白名单限制，但受其"缺失即兜底"总红线约束。

#### 3.9.3 音频 id 命名规范（与 10.5 插入点总表一一对应）

```
bgm_<scene>                         场景音乐
sfx_ui_<action>                     UI 操作（click/tab/send/ready/confirm/cancel）
sfx_card_<code>                     出牌（sha/shan/tao/jiu/wuzhong...，code 取自 sgs::CardSpec::code）
sfx_flow_<action>                   流程（draw/discard/judge_hit/judge_miss/damage/recover/
                                    dying/death/equip/turn/phase/timeout/warning/trustee/flee）
skill_<heroId>__<skillId>_<nn>     武将技能语音
voice_<heroId>__death_<nn>         阵亡语音
voice_<heroId>__win_<nn>           胜利 / 最佳（MVP）语音
voice_<heroId>__enter_<nn>         武将登场 / 选将语音
```

> ★`code` / `skillId` 未知时统一回落到 `sfx_card_generic` / `sfx_flow_generic`，**禁止因未知 id 报错**（与"未知 AskType 降级"同一纪律）。

#### 3.9.4 三层兜底（零音频文件也能跑）

| 层级 | 内容 | 触发条件 |
|---|---|---|
| ① 用户音频 | `SGS_ART_DIR/audio/` → `resources/audio/` 中按 id 命中的文件 | 正常 |
| ② 内置默认音频包 | 随程序分发的极短默认音（可选，`:/audio/default/`），非用户资源 | 用户未提供该 id |
| ③ **程序合成默认音**（`SgsAudioFallback`，最终兜底） | 运行时生成 PCM 波形，经 **`Qt5::Multimedia` 的 `QAudioOutput`（pull 模式：`start(QBuffer*)` 传入内存 PCM + `QAudioFormat`，单声道 44.1kHz/16bit）** 播放，**不依赖任何音频文件** | ①② 均缺失 / 音频设备不可用 |

**合成规则**（单声道 44.1kHz、16bit、指数衰减包络、峰值 −18 dBFS）：

| 类别 | 波形 / 基频 | 时长 | 说明 |
|---|---|---|---|
| `SFX_UI` | 正弦 660 Hz | 60 ms | 轻点击 |
| `SFX_CARD` | 三角波 440 Hz + 短噪声 | 120 ms | 出牌反馈 |
| `SFX_FLOW`（伤害） | 锯齿 220 Hz + 噪声 | 180 ms | 打击感 |
| `SFX_FLOW`（判定 / 警告） | 正弦 330 / 880 Hz 间歇 | 150 ms | 判定、倒计时剩余 5s |
| `VOICE` | 短正弦 520 Hz × 2 声 | 100 ms | **不伪造人声**；同时显示中文文字字幕（取 `i18n.js` 的技能名 / 牌名 / 阵亡文案或 `subtitles.json`） |
| `BGM` | 静默（不播放） | — | 界面与对局完全正常；设置页显示「未提供背景音乐」 |

> ★音频缺失时**绝不**用静默代替"应有反馈"以外的场景：所有插入点都必须有一次可感知的占位反馈或文字字幕，但不弹错误框、不记 ERROR 日志刷屏。
> ★**播放通道约束**：`SgsAudioProvider` 链接 `Qt5::Multimedia`；总体方案书 2.6.3 / 12.7 在 `SGS_BUILD_QT_GUI=ON` 时 `find_package(Qt5 ... COMPONENTS ... Multimedia)` 并链接 `Qt5::Multimedia`，`sgs_headless` 不含该组件。QML 一律经 `SgsAudio.play()`，禁止直接创建 `SoundEffect`/`MediaPlayer`（3.9.1）。设备不可用时静默降级且仍走 id 解析与字幕，不弹框、不记 ERROR。

#### 3.9.5 分组音量、并发与打断

| 组 | 音量设置项 | 并发上限 | 打断规则 |
|---|---|---|---|
| `BGM` | `volumeBgm`（默认 60%） | 1 路循环 | 场景切换交叉淡入 300ms；同一场景重复触发不重启 |
| `SFX` | `volumeSfx`（默认 80%） | 3 路 | 超出丢弃最旧；不打断 VOICE |
| `VOICE` | `volumeVoice`（默认 90%） | 1 路 | **新武将语音打断旧语音**；阵亡 > 技能 > 胜利 > 登场 > 出牌 |
| 全局 | `muteAll`（默认 false） | — | 静音时仍走 id 解析与字幕，不播放波形 |

★**循环的 Qt 5 实现口径**：`QMediaPlayer` 在 Qt 5.15 **没有** `setLoops()` / `QMediaPlayer::Infinite`（那是 Qt 6 API）。BGM 循环由 `SgsAudioProvider` 在 `mediaStatusChanged` 收到 `EndOfMedia` 时 `setPosition(0)` + `play()` 自行重播，其余状态标记槽位为空闲；仍只占 1 路并发，不额外占槽。

> ★**两项待挂接行为（2026-11-15 复审登记，D3-13）**：表中「场景切换交叉淡入 300ms」与本节的 `ducking`（Ask 弹出时 BGM 降 30%）都依赖 3.9.7 的三类 `SgsAudio.play()` 调用点，而**场景挂接属第 10 章**。当前 `SgsAudioProvider` 已实现分组音量、`QSettings` 持久化、BGM 单路循环与 `ducking` 属性，但交叉淡入与 QML 触发入口尚未接线；二者随第 10 章一并验收，本章不冒充通过。

- `QSettings` 持久化（11.3）；`SgsTheme.reduceMotion` **只影响动效，不影响音频**。
- Ask 弹出时可选 `ducking`（BGM 降至 30%，默认关闭）；`ReplayPage` 默认全部静音。
- 音频与 `EventFxLayer` **共用同一条按 `seq` 串行的事件队列**（10.3.2 第 6 条），避免同一次出牌播两遍。

#### 3.9.6 官方配音插入点分类依据

按游卡《三国杀》标准：武将台词分为**技能台词、阵亡台词、胜利（最佳/MVP）台词**与登场台词四类，且每类常有多条随机候选；官方还为每个武将的原画、技能与台词做整体打磨，并在特定武将/玩法上配专属 BGM 与鼓点。此外按棋牌游戏通行做法，还覆盖主菜单 / 对局 / 胜负的 BGM、UI 点击反馈与出牌 / 判定 / 伤害等事件音效。完整插入点清单见 **10.5**，本节只定义资源规范与兜底，不重复登记触发点。

#### 3.9.7 与事件层的挂接

> ★**本章只定义调用点规范，实际挂接属第 10 章（D3-12）**：当前 QML 仅展厅有两处演示调用，业务页 / 路由 / `currentAsk` 零调用；V3-12 的「逐项触发 10.5 插入点」改标顺延，不冒充通过。

`SgsAudio.play()` 的调用点只有三类：① `EventFxLayer` 在消费 `eventPushed` 时按 `evt → audioId` 映射（10.5）；② 页面路由变化时切 BGM；③ `currentAsk` 状态变化时的倒计时/超时提示。三类都走同一个 `SgsAudio` 单例，静态检查可枚举（V10-15）。

### 3.10 验收步骤

| 编号 | 验收项 | 方法 | 通过判据 | 自动/人工 |
|---|---|---|---|---|
| V3-1 | 资源白名单（静态检查） | 见本节 | `resources/images/` 只有 `heroes/**`、`cards/**`；全仓库除这两类外位图零命中；`audio/` 仅 `.ogg/.wav/subtitles.json`；`theme/` 仅 `.json`；无占位用位图 | 自动 |
| V3-2 | 自绘控件覆盖 | 见本节 | 3.2 表全部控件在零资源下正确渲染 | 自动+人工 |
| V3-3 | 主题单一来源 | QML 全量检索 `#RRGGBB` / 像素字号 / **字号令牌乘系数** / **裸圆角字面量** | 命中 0（主题包自身除外）；全部走 `SgsTheme.*`（十个 `font.*`、六个 `radius.*`） | 自动 |
| V3-4 | 资源访问入口统一 | QML 检索 `qrc:/art` / `qrc:/audio` / `file://` / **`PreserveAspectCrop`** / **缺 `cache:false` 的 Image** | 命中 0；位图走 `image://sgs/` + `PreserveAspectFit` + `cache:false`，音频走 `SgsAudio.play()` | 自动 |
| V3-5 | 全资源兜底 | 清空 `images/` `audio/` `theme/` `fonts/` 后 Mock 跑一局 | 3.5 表全部符合；零崩溃、零白屏、零报错、布局不跳动；**QML 零资源存在性分支**（剪影常驻底层 + 透明图透出） | 自动+人工 |
| V3-6 | 动态血量 | 构造 `maxHp=5` 与 `maxHp=3` | 血条格数正确且无截断 | 自动+人工 |
| V3-7 | 外部资源目录 | `SGS_ART_DIR` 指向含武将图的目录 / 空目录 | 有图显图；空目录回落内嵌与兜底，无报错 | 自动+人工 |
| V3-8 | 几何单一来源 | QML 全量检索区域宽高、座位坐标、卡宽字面量 | 命中 0；全部来自 `SgsTheme.size()/dp()`、`SeatRing` 或 4.5.5 公式 | 自动 |
| V3-9 | **主题包零代码换色** | 替换 `<name>.json` 的 `color.*` 后在设置页切换 | 3.8.6 全部页面背景 / 控件 / 文字色同步变化，QML 与 C++ 无任何改动；即时生效、对局不中断 | 自动+人工 |
| V3-10 | 主题包缺字段回落 | 删除主题包若干键 / 删除整个文件 | 逐令牌回落 `default.json`；无无色控件、无崩溃 | 自动 |
| V3-11 | 页面级样式矩阵 | 逐页核对 3.8.6（**第 4 章 15 个页面已落地，本轮补跑逐页取证**） | 3.8.6 矩阵全部 **19 行**页面 / 分区的背景、面板、控件、文字、描边、状态与矩阵一致 | 自动+人工 |
| V3-12 | **音频零资源** | 清空 `audio/` 后跑完整一局；**逐项触发 10.5 插入点顺延第 10 章** | 三层兜底 / 五类波形 / 分组音量 / generic 回落 / 不伪造人声全部可静态与离线判定；「逐场景触发」不得判通过 | 自动+人工 |
| V3-13 | **图片零资源** | 清空 `images/` 后跑一局 | 武将显示浅色背景 + 暗黑人形；卡牌显示官方背景 + 牌名居中靠上；尺寸与图框一致 | 自动 |
| V3-14 | **裁剪归一化** | 投入 1:1 / 16:9 / 9:16 三种比例武将与卡牌图 | 输出恒为 `ratio.hero` / `ratio.card`（默认 3:4 / 62:87）；比例与 `focusY` 均取自主题包而非代码常量；武将头部不被裁；不拉伸、不留边 | 自动 |
| V3-15 | 官方势力色 | 核对 `default.json` 与武将框描边 | 魏蓝 / 蜀红 / 吴绿 / 群黄灰，与 3.8.1 一致 | 自动 |
| V3-16 | **全站官方配色** | 逐页截图比对 3.8.6 矩阵 | 3.8.6 矩阵全部 19 行页面 / 分区均为暖褐 + 古铜金 + 朱砂；主操作无绿色按钮；绿仅用于在线点；对局桌面 `bg.table` 与手牌对比度 ≥ 4.5:1 | 人工 |
| V3-17 | **国风构件零位图** | 静态检查 `qml/controls/` + `resources/images/` | 3.8.8 九类形态（6 独立构件 + 3 内联效果 + 书法字族）全部自绘；`images/` 仍只有 `heroes/**`、`cards/**`；无背景图 / 按钮贴图 / SVG | 自动 |
| V3-18 | 非对局页自适应 | 1024×640 / 1280×800 / 1600×900 / 1920×1080 四档逐页测量 | 面板宽、大类大按钮、房间浮层均按 4.5 几何公式重排；无 420/240/300 之类写死值；无截断、无重叠 | 自动+人工 |
| V3-19 | 主题包换色不返工 | 替换 `default.json` 全套 `color.*` | 3.8.6 全部 19 行页面 / 分区与 3.8.8 九个构件同步换色，QML 与 C++ 零改动 | 自动+人工 |
| V3-20 | **官方控件样式逐项对标** | 逐页核对 3.8.5 全表 | 按钮组 / 指示线 / 计时条 / 滚动条 / 复选 / 下拉 / 开关 / Tab / Tooltip / 抽屉 / 加载态共 11 类控件均按表呈现；主操作无绿按钮；无原生 Qt 控件默认样式外露 | 人工 |
| V3-21 | **官方动画清单** | **本章验 FontFx 七模式能力面 + 展厅触发**；逐场景触发顺延第 10 章 | 七种廉价手段齐备、零位图零 Shader、双层描边、绕 Y 轴翻牌、逐字错位单条驱动；「逐场景触发」不得判通过 | 自动+人工 |
| V3-22 | 高 DPI 桌面适配 | 100% / 125% / 150% / 200% 缩放与双屏混合 DPI 各跑一遍 | 四区几何按逻辑像素重排、文字清晰不虚、无写死物理像素；`main.cpp` 已设 `AA_EnableHighDpiScaling` / `AA_UseHighDpiPixmaps` | 自动+人工 |
| V3-23 | **动画零资源 / 禁用清单** | 静态检查 `qml/fx/` 与 `qml/controls/` | `layer.enabled+Glow/DropShadow/Blur/ShaderEffect/OpacityMask`、`Repeater>6`、`PathAnimation`、位图序列帧、色值字面量、**屏幕震动**命中 0；全部动效只用属性动画 + `Rectangle`/`Text` | 自动 |
| V3-24 | **动画性能预算** | 结构前提静态判定；**8 人局逐帧 ≥55fps 转发布门禁**（现有只读开关只做单帧抓图，无法统计帧率） | 单组 ≤600ms、并发 ≤3 组、每组新增 Item ≤6；`reduceMotion` 零动画直接终态；`fx.*` 换肤后动画色同步变化 | 自动+人工 |
| V3-25 | **主题单文件换色确认** | 只改**源码树** `resources/theme/default.json` 的 `color.*` 与 `fx.*`，按总体方案书 2.6.1 重新安装 + 重启客户端；设置页切换 `<name>.json` 主题包各一次 | 3.8.6 的 19 行页面 / 分区、3.8.5 全量控件、3.8.8 九构件、3.7 全部动画语义色同步变化；QML 与 C++ 源码 diff 为空；不重建对局、不重发协议 | 自动+人工 |
| V3-26 | 服务器配置的软件兜底与出厂基线（**第 5 章已落地并 4/4 取证，本轮回填**） | 核对源码 `resources/config/servers.json` 出厂内容；四级读取 / 删除 / 写坏 / 注入非法条目后启动 | 出厂仅 1 条 `本地服务器` / `127.0.0.1` / `7777` / `7778` / tcp / `builtin=true`，内置兜底内容一致；逐条跳过非法项 + Toast 条数；全无效时启用内置默认条目并自动展开添加表单；零崩溃、零白屏、列表有引导 | 自动+人工 |

#### 3.10.1 诊断开关（为可验收性增加的只读能力）

`sgs_qt.exe` 提供三个**只读诊断开关**，不带参数启动时行为完全不变。它们是产品自带的开发者自检能力，不是测试专用代码，也不引入任何测试框架依赖：

| 开关 | 行为 | 支撑的验收项 |
|---|---|---|
| `--dump-theme [--theme <name>]` | 打印主题解析结果（包名 / `revision` / 安装目录 / 可用包列表 / 各段令牌）后退出，不建窗口 | V3-9 / V3-10 / V3-14 / V3-19 / V3-25 |
| `--dump-art <id> [--w <px>]` | 走一次 `image://sgs/` 归一化，打印输出尺寸 / 输出比例 / 是否占位 | V3-7 / V3-13 / V3-14 |
| `--dump-shot <png> [--shot-size WxH] [--shot-delay ms]` | 建真实窗口 → 可选 resize → `QQuickWindow::grabWindow()` → 存 PNG，并打印 `shot.size`（物理）/ `shot.logical`（逻辑）/ `shot.dpr` / `shot.ok` | V3-5 / V3-18 / V3-22 |

★`--dump-shot` 必须在**真实窗口平台**下运行；`offscreen` 平台窗口从不 expose，`grabWindow()` 返回 0×0 空图（`shot.ok=0`）。其他两个开关可用 `offscreen` 加速。

**★2026-11-15 补登记（D3-14）**：第 4–8 章为逐页取证又增加了 `--page <pages/XxxPage.qml>` / `--dump-route` / `--dump-geometry` / `--dump-seat-layout` / `--dump-tabs` / `--settings-tab` / `--dialog` / `--match-kind` / `--lobby-category` / `--lobby-mode` / `--seat-count` / `--exit-confirm` / `--shot-crop` / `--mock-pve` 及一组配置类 `--dump-*` 开关。**`--page` 是 `Loader.source`，必须传 `pages/XxxPage.qml` 相对路径**，传裸页名会得到空白图但 `shot.ok=1` 仍为真；所有截图脚本必须同时核对运行期 `route.page`。`--set-pve-prefs` 是唯一写用户态文件的例外（不属只读诊断）。

> ★QML 的 `console.log` 经 `main.cpp::sgsMessageHandler` 统一改道 **stdout** 并加 `qtlog.<级别>=` 前缀，实际形态是 `qtlog.debug=route.page=StyleGallery`；脚本不能用 `startswith("route.page=")`，也不能只看 stderr 判「零 QML 报错」。

#### 3.10.2 2026-11-15 全面复审修订说明（代码与方案书同步）

| # | 差异 | 处置 | 理由 |
|---|---|---|---|
| D3-1 | 3.8.5 表格写「圆角 0 / 2」，但 `radius` 段只有 `sm/md/pill` 三个令牌，QML 出现 5 处裸圆角字面量 | **改代码 + 改方案书** | 新增 `radius.none/hair/tiny` 令牌并替换 5 处；方案书补写简写口径。红线不放松，改为「有令牌可引用」 |
| D3-2 | 三处武将框用 `status === Image.Ready` / `visible: !heroImage.visible` 判显隐；provider 缺图返回 1×1 透明时 status 仍 Ready，剪影被一起藏掉，零资源下武将名 / 势力字全丢 | **改代码** | 3.5 兜底纪律① 明文禁止资源存在性分支；改「剪影常驻底层 + 图叠上层」。这是正式环境同样可见的信息丢失，不能当 Mock 问题放过 |
| D3-3 | 三处用 `Image.PreserveAspectCrop`，且未设 `cache:false` | **改代码** | 3.4 明禁 Crop（会裁头）、3.8.7 要求所有 `Image.cache:false`；provider 已归一化比例，`PreserveAspectFit` 等比填满即合规 |
| D3-4 | 方案书 3.4「比例不得写成 C++ 常量」与 `SgsArtProvider.cpp` 四个 `constexpr` 兜底值冲突；3.4 算法第 ② 步写 `PreserveAspectFit`，实现用 `IgnoreAspectRatio` | **改方案书** | 主路径确实读 `tokenNum("ratio.*")`（V3-14c 定量验证），兜底值只在主题包彻底损坏时可达；先裁成目标比例再填满不产生形变。登记例外与语义澄清，不放宽主路径 |
| D3-5 | 3.6 白名单②「手牌区牌图」无任何 QML 消费点，`image://sgs/card/` 是死通道 | **改方案书** | 位图白名单是「允许」不是「必须」；牌名 / 花色点数 / 类型名是动态文本，位图会盖掉信息。收敛为「可选扩展、当前未启用」并保留 provider 能力面 |
| D3-6 | 3.8.8 称「九个构件」，实际只有 6 个独立 `.qml` | **改方案书** | 九个是视觉形态数：6 独立构件 + 3 类内联效果 + 书法字族；静态判据 V3-17 按九类形态判定 |
| D3-7 | 3.8.8 写「不用 `Repeater` 逐项建树」，`InkScene` 用 `Repeater { model: ink.strokeCount }`（默认 5） | **改方案书** | 与 3.7.4「`Repeater` 动态粒子 > 6 禁用」冲突时以性能红线为准；5 项静态、不跑动画，实质合规，登记白名单 |
| D3-8 | 3.7.4 A 写禁「`Behavior` 绑定抖动」，但 V3-23 静态清单未列 `Behavior`，且工程有数十处状态过渡 `Behavior` | **改方案书** | 明确禁的是「窗口 / 父容器尺寸重绑定当动画播」（`SgsDrawer` 已改 states/transitions）；控件状态过渡属允许白名单 |
| D3-9 | 3.8.1 字号红线禁止乘系数，第 8/10 章在座位卡 / 装备槽 / 特效层引入 17 处 `font.caption * 0.7~0.85`（最低 9.8sp）与 1 处 `font.huge * 3` | **改代码 + 改方案书** | 低于 11sp 下限，是真可读性缺陷；统一新增 `font.micro=11` / `font.decor=180` 两个令牌替换 18 处，QML 零乘系数且随换肤变化；方案书把「八个令牌」改为十个并澄清几何用字号作比例单位不属禁令 |
| D3-10 | 3.8.7 示例 JSON 只有 8 段，实际 `default.json` 有 10 段（`alpha` / `size` / `ink` / `timing` 为后续章节新增） | **改方案书** | 示例是精简示意，补登记令牌全集，避免「缺字段」误判 |
| D3-11 | 3.9.4 写 `QAudioOutput` push 模式，实现是 `start(QBuffer*)` 的 pull 模式 | **改方案书** | 用词不精确，功能等价（零文件播内存 PCM） |
| D3-12 | 3.7.2 十个指定场景特效与 3.9.7 三类音频调用点**场景层根本没接**：`GamePage` 的 `EventFxLayer` 是 `enabled:false` 空占位，QML 只有展厅两处 `SgsAudio.play()` 演示 | **改方案书 + 改验收文档（顺延且不冒充通过）** | 属第 10 章 `EventFxLayer` + `FxRegistry` + 10.5 插入点交付物（方案书 1.5 推进步骤、D4-14 已裁定）；本章只交付 FontFx 七模式能力面。V3-21 / V3-12 的「逐项触发」改标顺延 |
| D3-13 | 3.9.5「BGM 交叉淡入 300ms」与 `ducking` 的 QML 触发入口未实现 | **改方案书（顺延登记）** | 二者依赖 3.9.7 挂接，随第 10 章验收；C++ 侧属性 / 循环 / 持久化已落地 |
| D3-14 | 3.10.1 只登记三个只读诊断开关，实际已扩展到十余个，且 `--set-pve-prefs` 会写用户态文件 | **改方案书** | 补登记开关清单、`--page` 路径纪律、`route.page` 取证纪律与唯一写态例外 |
| D3-15 | L1 门禁多条判据被注释喂绿 / 空 glob 恒真 / 只查字样 / `or` 二选一；L2 用 stderr 判零报错恒真、17 个截图用例全不校验 `route.page`、`SKIP` 不影响退出码 | **改判据** | 补 `code_only()` / `cmake_code_only()` / 扫描基数下限 / `json.load` 实接 / stdout `qtlog` 告警解析 / `shot_ok()` 三件套 / SKIP 计入退出码 |
| D3-16 | **L2 九张截图全部取错页面**：第 4 章起 `main.qml` 是路由壳，不带 `--page` 时 9 张 PNG 全是「选择服务器」页，文档 8.5 却声称是展厅四档布局 / 纸白人形 | **改判据 + 改验收文档** | `--page` 必须钉 `gallery/StyleGallery.qml`，并新增 `--page` 生效反向对照证据；`shot.ok=1` 不等于页面加载成功 |
| D3-17 | `S10_ch3_测试与验收.md` 停留在 2026-11-10：L1 写 69（实为 73→88）、V3-11/16/24/26 以「本章无页面 / 未创建 servers.json」为由顺延 | **改验收文档** | 15 页面、路由壳、`GamePage` 叠加态、`servers.json` 四级读取、第 4/5 章 24/24 与 26/26 取证均已落盘；本轮补跑逐页与展厅取证并回填，帧率 / 听感 / 双屏 DPI 如实保留为环境限制或发布门禁 |
| D3-18 | 大厅房间行「模式」列贴 `identity_normal` 原文、大类小字贴框架 `category`（`sanguosha_identity`），关键字过滤只认英文标识；Mock 房间行的 `category` 直接填了 mode_id、`label` 缺 `;mode=` 子串 | **改代码 + 改判据** | 模式列走 `displayName()`、大类小字走 `categoryOf()` 中文（与模式名重复即不显）、过滤同步改中文；Mock 行按真实 `room_entry` 契约填 `sanguosha_identity` + `;mode=`；新增 `V6-17j` 锁死「不得直贴框架 category」 |

---

## 4. 骨架与 Mock 联调（阶段 A 收口）

**本章定位**：总体方案书 12.8 阶段 A 的交付物是"QML 工程 + MockGameClient"。S9 只做到了 hello-world 占位，本章把骨架补成"可路由、可独立跑通全界面"的壳，并锁定 **Mock ↔ 真实** 的切换机制——这是后续所有页面能"先 Mock 开发、后期零改动绑定"的前提。

### 4.1 业务层暴露方式（锁定，不可再改）

现有 `apps/sgs_qt/main.cpp` 已采用：

```cpp
GameClient client;                                   // 栈上对象，C++ 持有
QQmlEngine::setObjectOwnership(&client, QQmlEngine::CppOwnership);
engine.rootContext()->setContextProperty("gameClient", &client);
```

**本文锁定为唯一方式**：**业务层** QML 侧一律以 `gameClient.xxx` 访问（`gameClient.handCards`、`gameClient.answerAsk(...)`、`gameClient.onAskReceived`…）。理由：
- 与 S9 骨架既有实现一致，不引入第二套访问方式；
- `setContextProperty` 对"编译期换桩"最友好（`main.cpp` 里 `#ifdef` 选类型，上下文属性名与变量名都保持 `gameClient`）；
- 栈上对象由 C++ 持有 + `CppOwnership`，无引擎析构二次释放风险（12.4.1）。

> **★2026-11-15 复审修订 D4-6**：原写「唯一方式为 `setContextProperty`、避免 `qmlRegisterSingletonType`」，与实现不符——`main.cpp` 另外注册了 `SgsTheme` / `SgsIcons` / `AppUi`（QML 单例，`qmlRegisterSingletonType(QUrl)`）和 `SgsServerConfig` / `SgsModeUiPolicy` / `SgsPvePrefs` / `SgsLoginPrefs` / `SgsReplayCatalog`（C++ 实例，`qmlRegisterSingletonInstance`）。这些是**设计系统 / UI 本地态 / 用户态配置**，不是业务层；QML 的 `id` 不能跨文件引用，15 个页面必须用单例共享同一份。故口径收窄为「**业务层唯一**」，上述基础设施单例一律 `CppOwnership` 或纯 QML 定义，不持有 C++ 裸指针所有权，12.4.1 红线不破。**改方案书不改代码**：把可用且已落地的单例改回 context property 会破坏跨文件引用，属功能倒退。

### 4.2 Mock ↔ 真实切换机制

- **编译期切换（推荐）**：`apps/sgs_qt/CMakeLists.txt` 加 `option(SGS_QT_USE_MOCK "use MockGameClient" OFF)`，`main.cpp` 用 `#ifdef SGS_QT_USE_MOCK` 在 `GameClient` / `MockGameClient` 两种类型间切换（含头文件条件包含），**变量名与上下文属性名保持不变**（都是 `gameClient`）。
  > **★D4-7（2026-11-15 复审修订）**：原文及 4.2 相关表述写「只改 `main.cpp` 一行类型」，实际是**条件编译块**（头文件的条件 include + 栈上对象的类型选择），并非单行类型替换；改动点仍只在 `main.cpp`，QML 零感知这一结论不变。属表述偏差，改方案书。Mock 变体的实际构建 / 安装目录按总体方案书 2.6.1 阶段五隔离到 `examples/build-mock/sanguosha_client` 与 `examples/install-mock/sanguosha_client`，**不覆盖 install-release**。
- **QML 侧零感知**：因为两者属性/信号/`Q_INVOKABLE` 完全同名（G-xx 补齐必须双实现同步），QML 不需要任何 `#ifdef` 或运行时判断。
- **禁止**：在 QML 里判断"当前是不是 Mock"（会破坏阶段 B 的零改动绑定）。
- **★与正式构建的关系**：`SGS_QT_USE_MOCK=ON` **仅用于开发期验证构建**（阶段 A / V4-1 的 Mock 冒烟）；正式 Release 构建不带该开关，产物不含 `MockGameClient`。两种构建的完整命令、构建 / 安装目录一律以总体方案书 **2.6.1 阶段五** 为准（含 Mock 变体），本文不重述；QML 工程对两者零改动（4.2 / V4-3）。

### 4.3 页面路由与生命周期

- `main.qml`：**唯一 `Window` + 唯一 `Loader`** 承载页面；页面切换由**状态驱动**，不靠按钮硬跳转。
  > **★D4-8 / D4-9（2026-11-15 复审修订）**：原写 `ApplicationWindow + StackView/Loader`、`registering/selectedMode/heroPicking/matching 是 main.qml 的四个 UI 本地态`，与实现及本章 4.4 / 验收文档第 1 节自相矛盾。实际根元素是 `Window`（`main.qml:22`），只有 `Loader`（`main.qml:92`）、无 `StackView`（状态驱动路由不需要回退栈）；UI 本地态统一放在 `qml/state/AppUi.qml` 单例（10 项，含 `resultVisible` / `subPage` / `replayMode` / `pveSeatCount` 等，不止四个）。`AppUi` 用 QML 单例而非 `main.qml` 属性，理由是 15 个页面都要跨文件读同一份。**改方案书不改代码**。
- 状态机（判据除显式标注的 UI 本地态外，全部来自 `gameClient` 属性）：

  | 状态 | 进入条件 | 页面 |
  |---|---|---|
  | 选择服务器 | `!connected` | `ServerSelectPage` |
  | 已连接未登录 | `connected && !loggedIn && !registering` | `LoginPage` |
  | 注册 | `connected && registering` | `RegisterPage`（保持当前连接，返回即回 `LoginPage`） |
  | 首页（模式选择） | `loggedIn && !selectedMode && !inRoom && !inMatch && !heroPicking && !matching` | `ModeSelectPage` |
  | **选将（★UI 本地态，兜底）** | **`heroPicking && !inGame`** | **`HeroPickPage`**（4.5.8；仅旧服务端 / `GameStartPush` 缺失时兜底；正常链路选将是对局页浮层） |
  | 模式大厅 | `loggedIn && selectedMode && !inRoom && !inMatch && !heroPicking && !matching` | `ModeLobbyPage` |
  | **匹配 AI / 竞技场占位（★UI 本地态）** | **`matching`**（大厅「人机对战」页签点「开始对战」） | **`MatchPage`**（7.1 / 7.2；★**优先于首页、模式大厅、`inRoom` 与 `inGame`**） |
  | 匹配中（竞技场 S10 预留） | `inMatch` | `MatchPage`（S10 启用后接 `startMatch`/`matchWaitSec`；本期不触发） |
  | 房间 | `inRoom && !inGame && !heroPicking` | `RoomPage` |
  | 对局 | `inGame`（选将期叠加 `HeroPickDialog` 浮层） | `GamePage`（★优先于 `heroPicking`：匹配完成即进入对局页） |
  | 结算 | 收到 `gameOver` 且 `!inGame` | `ResultPage` |
  | 回放 | `--replay` / 录像查看器模式 | `ReplayPage` |

  > `registering`、`selectedMode`、`heroPicking`、`matching` 是 `main.qml` 的四个 **UI 本地态**（不进协议、不写 `GameClient`）：`heroPicking` 由 `currentAsk.type===17` 置位，★**由 `heroPickDone`（`GameStart` 事件）清位**——`GameStartPush` 已提前到选将前，不得再用 `inGame` 清位，否则选将浮层会被提前收掉。**本人应答后 `currentAsk` 清空时不清位**（其余玩家仍在选将），非选将的新 Ask、超时（G-03 系统代答）各自清位；`matching` 由大厅「人机对战」页签「开始对战」点击置位，收到 `pveSessionStarted` 且 `MatchPage` 最短展示时长满足后清位，取消 / 失败亦清位；★**置位期间首页 / 模式大厅 / 房间 / 对局四态一律不激活**（4.3 判据中的 `!matching` 与优先级共同保证唯一页面，程序员不得只判 `currentAsk`）。★选将对话框的身份 / 主公字段来自 `AskPush` 字段 14–17，不新增 `Q_PROPERTY`；第 2 章其余补充项见 2.7 C 表。退出登录只清本地态并回 `LoginPage`，**切换服务器**才断开连接回 `ServerSelectPage`。

- **★完整开局链（源码时序，普通场与 PVE 完全一致）**：

  ```
  房主 startGame() / createPveSession()
      → 服务端 assign_roles（随机身份）→ setup_hero_selection（候选池）
      → GameStartPush（★提前：座位号 / 主公身份 / self_role）→ applyStart() → inGame=true
      → GamePage（按座位就座、主公亮出）内 HeroPickDialog：
          主公 AskPush(type=17, phase=1) → 单列对话框（身份 → 候选 → 倒计时）
      → 主公应答 → 其余座位同时 AskPush(type=17, phase=2, lord_hero_id=主公已选)
          → 非主公双列对话框（主公已选择武将 / 本人身份 / 候选 / 倒计时）
          → 真人应答；AI 座位由服务端 tick_hero_pick() 自动选将
      → on_all_hero_picked() → 发牌 + 首回合 → GameStart 事件 → heroPickDone=true
      → 选将 / 等待浮层同时收口 → SeatStatePush 亮出全员武将 → 正式开战
  ```

  ★**`inGame` 必须优先于 `heroPicking`**：`GameStartPush` 已提前下发，匹配完成即应进入对局页；若仍按 `heroPicking` 先切整页，会退回「先选将、再进对局」的旧流程。`heroPickDone` 是选将浮层与身份提示的唯一收口信号。

- **★流程顺序（产品级有意偏离，见 4.5 开头）**：**选服务器 → `connectToServer()` → 登录 / 注册 → 首页模式选择 → 模式大厅 → 房间 → 选将 → 对局**。账号按服务器隔离，改昵称在玩家资料页、改密在设置「账号安全」。
- **异步顺序红线**（12.4.1 第 4 条）：`connectToServer()` 后必须等 `connectedChanged(true)` 再 `login()` / `registerAccount()`；`login()` 后必须等 `loggedInChanged(true)` 再建房/入房/匹配。QML 侧用 `Connections { onConnectedChanged / onLoggedInChanged }`，**禁止**在按钮点击事件里连写两个调用。

### 4.4 骨架交付物

1. `main.qml`（路由 + 全局 `Toast` 层 + 全局对话框层）；
2. 各页面占位文件（按 1.4 目录建立，内容可为占位，后续章节逐个填充）；
3. `SgsTheme.qml` / `SgsIcons.qml`（第 3 章）；
4. `SgsArtProvider` 注册（`main.cpp`）；
5. `option(SGS_QT_USE_MOCK)` 与 `main.cpp` 切换分支；
6. `resources/resources.qrc`（可先为空资源清单，但目录与 qrc 必须建立）。

### 4.5 页面布局设计（服务器选择 · 登录 / 注册 · 首页 / 模式大厅 · 房间 · 对局 · 结算）

4.3 定义了"什么状态显示哪个页面"，本节定义"**每个页面长什么样**"（只写结构）。★**每个页面的背景色、控件颜色与控件样式一律以 3.8.6 页面级样式矩阵为唯一规定**，官方国风构件的自绘实现见 3.8.8，本节不另写颜色。

**官方页面基线（游卡《三国杀 Online》十周年版本）**

| 官方叫法 | 本文页面 | 主要职责 |
|---|---|---|
| 游戏大区选择 | `ServerSelectPage` | 服务器列表、在线绿点、进入游戏 |
| 登录界面 | `LoginPage` | 账号密码（标签+输入框+Tab 链）、记住密码、注册入口、切换服务器、右下角单行状态 |
| 注册游卡通行证 | `RegisterPage` | 基于当前服务器创建账号 |
| 选将 | `HeroPickDialog`（对局页内浮层） | 身份提示、主公已选武将、候选武将、倒计时（4.5.8；匹配完成即进入对局页，`HeroPickPage` 仅兜底） |
| 主界面「选择一个模式」 | `ModeSelectPage` | 中央大类大按钮、左上个人中心、右侧竖排 4 枚玉牌功能列、顶部公告横幅（与资料卡同一行居顶） |
| 模式主界面 / 房间列表 | `ModeLobbyPage` | 窄标题栏、带边框 tab 控件（公共筛选区在 tab 右侧）、tab 下方操作行、聊天气泡弹窗 |
| 房间 / 牌局 / 结算 | `RoomPage` / `GamePage` / `ResultPage` | 座位、对局四区、结算 |

**★有意偏离清单（仅此四条，其余一律按官方）**

| # | 条目 | 官方 | 本工程 | 理由 |
|---|---|---|---|---|
| 1 | **流程顺序** | 先登录游卡通行证，再选择大区 | **先选服务器 → 建立连接 → 再登录账号**；注册也基于当前服务器；账号按服务器隔离 | 服务器由多个群主各自部署，客户端只有一个，账号体系随服务器走，未建连时无从校验账号 |
| 2 | **改密 / 改昵称入口** | 官网账号中心 / 个人信息面板 | 改昵称在**玩家资料页**（`ProfilePage` 基本资料 tab）；改密在**设置页「账号安全」tab**。登录页与注册页不提供这两个入口 | 用户指定；改密走框架 0x0016，成功后吊销 token 必须重登；★改密属「账号与安全」，不混进玩家资料（2026-11-13 评审） |
| 3 | **全屏立绘背景** | 全手绘武将立绘 / 动态壁纸 | `InkScene.qml` 自绘水墨近似 | 位图白名单不放宽（3.6 / 3.8.8），仍只允许武将图与卡牌图两类 |
| 4 | **官方无能力的功能** | 商城 / 三国秀 / 活动 / 战功 / 助手 / 信件 / 第三方登录 / 手机号实名 / 找回密码 | 不实现、不占位、不做禁用态 | 服务端主框架无对应协议，一切以已落地能力为准 |

**页面外框**

```
┌─────────────────────────────────────────────┐
│ TopBar      个人中心 / 连接状态 / 右上功能组   │  ← 2026-11-13 起**仅 RoomPage 等外框页**；
│                                             │     首页改右侧竖排功能列、大厅改窄标题栏
├─────────────────────────────────────────────┤
│                                             │
│ ContentArea     本页主体（StackView 承载）   │  ← 唯一随页面变化的区域
│                                             │
├─────────────────────────────────────────────┤
│ StatusBar    版本 / 延迟 / 提示（可选）      │  ← 全局常驻，可折叠
└─────────────────────────────────────────────┘
   ↑ Toast 层（顶部悬浮）  ↑ Dialog 层（模态遮罩）  ↑ Ask 面板层（仅 GamePage）
```
`ServerSelectPage` / `LoginPage` / `RegisterPage` 为**沉浸式全屏页，不挂 TopBar**（对标官方登录链）。

**★非对局页统一自适应几何（禁止写死 px）**

| 项 | 公式 | 说明 |
|---|---|---|
| 设计基准 / 最小视口 | `1280×800` / `1024×640` | 与 4.5.5、11.4、V11-5 一致 |
| 缩放因子 | `s = clamp(min(W/1280, H/800), 0.80, 1.60)` | 只用于字号、描边、圆角、图标等 `SgsTheme.dp(x)` |
| 页面安全边距 | `margin = clamp(round(0.06·W), 48, 120)` | 全屏页左右留白 |
| 居中面板（选择/登录/注册） | `panelW = clamp(round(0.32·W), 380, 520)`；`panelH ≤ 0.72·H` | 替代固定 420 宽；内容超高则内部滚动 |
| 大类大按钮 | `btnW = clamp(round(0.17·W), 180, 260)`；`btnH = clamp(round(0.09·H), 64, 92)` | 右侧竖排，整组垂直居中，纵向间距 `clamp(round(0.02·H), 16, 28)` |
| 房间列表浮层 | `lobbyW = clamp(round(0.62·W), 640, 1040)`；`lobbyH = clamp(round(0.72·H), 420, 700)` | 居中，四周留 `margin` |
| 断点 | `W < 1100`：面板/大按钮降一级、右上功能收进「更多」；`H < 700`：面板最大高 `0.82·H`、大按钮 `btnH` 降一级 | 与 4.5.5 断点表同一口径 |

**全局约束**：① 窗口变化按本节公式与 **4.5.5 四区比例公式**重新分配 + `SgsTheme.dp(x)` 缩放（禁止写死 px、禁止整体等比拉伸）；② TopBar 的昵称/积分来自 `myNickname`/`myScore`，**不随页面切换重建**；③ Toast 与 Dialog 层挂在 `main.qml` 根部，**不属于任何页面**，页面切换不销毁；④ 对局页 `GamePage` 的四区几何以 **4.5.5** 为准。

#### 4.5.1 `ServerSelectPage` 服务器选择页（官方「游戏大区选择」）

**产品定位**：客户端只有一个，服务器由不同群主各自部署；玩家**先选服务器 → 建立连接 → 再登录账号**，账号归属该服务器（不同服务器账号不互通）。这是 4.5 开头「有意偏离①」，不做成官方的「先登录通行证再选大区」。

★**交互主规则**：**单击服务器显示名（整行）即发起连接**，不再需要二次点「进入游戏」确认；选中行高亮仅是视觉反馈，点击动作直接落到 `connectToServer()`（5.1）。服务器列表来自 `servers.json`（1.4 / 5.1），支持**界面增 / 改 / 删**与**直接编辑 JSON** 两条通道。

| 区域 | 内容 |
|---|---|
| 全屏底 | `InkScene.qml` 自绘水墨场景（3.8.8），零位图 |
| 居中牌匾面板 | `GiltFrame` 双线回纹金框 + 四角角花 + `PlaqueTitle`「选择服务器」书法金字；尺寸按 4.5 的 `panelW/panelH` |
| 服务器列表 | 每行：**服务器显示名**（唯一主文案，群主自定义，对标官方大区名）+ 别名说明 + 右侧在线绿点（`semantic.online`，取 `reachable`）+ `lastUsed` 时间；按 `lastUsed` 倒序；行数超出内部滚动；选中行 2dp `gold.bright` 金描边；**行尾两枚自绘图标按钮「编辑」「删除」**（`builtin=true` 的删除按钮禁用并显提示） |
| 列表上方 | **本次实际命中的配置文件路径**小字（`SgsServerConfig.activePath`，四级回落后显示真正读到的那一份；无命中才回落到写回目标 `userPath`）+ 「**重新读取配置**」文字按钮（外部直接改 JSON 后点此生效，不重启；解析失败 / 非法条目以中文 Toast 告知） |
| 底部 | 折叠区「**添加服务器**」→ `ServerEditDialog`：`name` / `alias` / `host`（**IPv4 或域名**）/ `port` / `wsHost` / `wsPort` / `transport`；次要按钮「进入上次使用的服务器」（`defaultId` / `lastUsed` 最新） |
| 字段校验（保存时） | `name` 非空且不与现有条目重名；`host` 为合法 IPv4 或域名（禁 `http://`、禁路径、禁空格）；`port/wsPort` ∈ [1,65535]（`wsPort=0` 表示回落 `port`）；`transport` ∈ `tcp`/`ws`；`id` 由程序生成且唯一。校验失败在表单内逐项红字提示，**不写文件** |
| 状态 | 连接中整行转圈且禁用点击、其余行置灰；失败 Toast 显示原因并把 `reachable=false` 写回 JSON；client/core/proto 三版本号移入 StatusBar，不占面板 |
| 版本校验呈现 | 连接建立后进 `LoginPage`，**右下角单行状态**（`〈服务器显示名〉 · 已连接/未连接 · 版本校验中/校验通过/版本不匹配`，`width` 上限 + `ElideLeft` 兜底，保住末尾版本状态）；两层校验见 5.2，**不通过则模态升级框阻断登录与重连** |

**要点**：★心跳间隔与超时不提供输入（12.2 配置一致性红线）；连接成功后**不写页面跳转**（由状态机自动进 `LoginPage`）；服务器条目为空时显示引导文案并自动展开「添加服务器」；登录页 / 注册页 / 首页只显示**当前服务器显示名**，不暴露 host/port 调试串。★**服务器名 → 连接参数**的映射只存在 `servers.json` 一处，UI 任何位置不得另存一份。

#### 4.5.2 `LoginPage` 登录页 / `RegisterPage` 注册页

**★能力边界（一切以服务端主框架已落地能力为准）**：主框架只提供 `login(user,pwd)` / `loginOrRegister(user,pwd)` / `registerAccount(user,pwd)` / `createNickname()` / `changeNickname()` / 改密 0x0016。故**不做**手机号 / 短信验证码 / 邮箱 / 实名认证 / 第三方（微信、QQ）授权 / 游客登录 / 忘记密码与找回 / 扫码下载 / 用户协议勾选——这些官方有、主框架无对应协议，不实现、不占位、不做禁用态。

**A. `LoginPage`（官方登录页形态；2026-11-13 按行业标准重做）**

| 区域 | 内容 |
|---|---|
| 全屏底 | `InkScene`（与 `ServerSelectPage` 同源，换笔触不换色系） |
| 居中卡 | `GiltFrame` + `PlaqueTitle`「三国杀」；其下一行小字「账号归属当前服务器：〈当前服务器显示名〉」 |
| 表单 | **标签 + 输入框**两行：`账号` / `密码`（`SgsTextField`，密码 `echoPassword`）；标签列宽固定、输入框吃剩余宽度；表单与「登录」按钮之间留一段呼吸间距（`gapSm`）；卡片高度按内容自适应（上限 `panelH`） |
| 卡片下方 | 同一行左右分置：**左「记住密码」**（`SgsCheckBox`）/ **右「注册新账号 ›」**（金色文字链 → `RegisterPage`） |
| 右上 | **只保留「切换服务器」**（断开回 `ServerSelectPage`）。★**不设「设置」按钮**——设置必须登录后才可用（用户定稿） |
| 右下角 | 单行状态：`〈服务器显示名〉 · 已连接/未连接 · 版本校验中/校验通过/版本不匹配`，三类信息用「·」分隔，只占一行、不挤占卡片（5.2） |
| 键盘 | **Tab 焦点链**：账号 → 密码 → 登录 → 记住密码 → 注册新账号 → 回到账号（`SgsTextField.tabNext` + `KeyNavigation.tab`） |
| 记住密码 | ★**只持久化登录页表单预填值**（`SgsLoginPrefs`，用户态 `QSaveFile`，密码做可逆混淆，仅避免明文可见）；进页面自动回填；提交时落盘；取消勾选立即删文件。**不进 SDK 凭据缓存、不自动登录**（5.1 / 5.3 红线不变） |
| 状态 | 两层版本校验（5.2）任一不通过 → 模态升级对话框，**阻断登录与重连**（不提供"仍要继续"）；校验未完成时「登录」按钮禁用并显示「校验中…」；登录后不发任何业务请求 |

> ★**已删除项（2026-11-13 用户定稿）**：「账号不存在时自动注册」复选框不符合行业标准，登录页不再暴露。`GameClient::loginOrRegister()` / `autoRegister_` 的 C++ 契约**保留**（供注册链路与既有测试使用），但 UI 不再提供该入口——注册统一走「注册新账号」独立页。

**B. `RegisterPage`（基于当前服务器注册）**

| 区域 | 内容 |
|---|---|
| 全屏底 | 与 `LoginPage` 同源，顶部牌匾下显示「注册于：〈当前服务器显示名〉」 |
| 居中卡 | `GiltFrame` + `PlaqueTitle`「创建账号」；**账号 / 密码 / 确认密码 / 昵称（可选）**；`GiltButton`「注册并登录」；次按钮「返回登录」 |
| 校验 | 账号非空、两次密码一致；密码规则与账号占用按主框架错误码呈现（不本地自造规则）；昵称违规 / 占用 / 冷却 / 已有昵称四类失败码逐条中文提示（5.3） |
| 链路 | `registerAccount(user,pwd)`（或 `loginOrRegister(user,pwd)`）→ 等 `loggedInChanged(true)` → 填了昵称则调 `createNickname()` → 进 `ModeSelectPage`。★账号与昵称都归属**当前已连接的服务器**，不跨服 |
| 要点 | 注册页**不提供**改密 / 改昵称入口；改昵称在玩家资料页（4.5.3 C），**改密在设置页「账号安全」tab**（4.5.3 D / 5.3） |

**流程与强制分支**

1. 首次登录无昵称（老账号 / 自动注册路径）→ 进首页后由**个人中心**显示「未设置昵称」红点并强制引导 `createNickname()`（`NicknameDialog`，z=50），**在完成创建前不开放建房 / 入房 / 匹配**（不可跳过）；注册页填了昵称则注册链路直接创建。
2. 昵称失败四分支逐条呈现：`10003`（违规，**不回显原词**）/ `10004`（已占用）/ `10005`（冷却，显示剩余时间）/ `10006`（已有昵称，应走修改）/ `10007`（尚无昵称）。
3. **版本不匹配** → 模态升级对话框，阻断重连。
4. 登录后不发任何业务请求（模式列表 / 公告由 `ModeSelectPage` 进入时触发，房间列表由 `ModeLobbyPage` 进入时触发）。

#### 4.5.3 登录后两级页面：`ModeSelectPage` 首页 / `ModeLobbyPage` 模式大厅

> ★官方十周年为**两级信息架构**：登录后主界面「选择一个模式」，点模式才进入该模式主界面（房间列表 + 建房 / 快速加入）。本工程按此拆成两页，不用单页三栏仪表盘；**「右下建房 / 快速加入」仅为官方参照**，本工程实际位置是 4.5.3 B 的 **tab 控件下方操作行（整排居右）**（2026-11-13 三次修订，避免与官方描述混淆）。
> ★**信息架构三次修订（2026-11-13 用户定稿，代码已落地，本节为准）**：
> ① 首页**取消顶部横排标题栏**（不符合三国杀风格）→ 大类入口**居中**，功能按钮**竖排贴右**；
> ② 首页**音量按钮移除**，三组音量并入「设置 → 音频」；
> ③ 首页公告横幅由**底部上移到顶部**，去掉红色「公告」印章，改小喇叭 + 金色「公告」+ 滚动正文；
> ④ 大厅顶部改为**很窄的标题栏**（滚动横幅 + 设置 + 返回首页），不再复用首页那套顶栏；
> ⑤ 大厅 tab 控件**整体带边框、水平占满宽度**，内容区不再套外框；搜索 / 无密码 / 等待中作为**公共筛选区**贴在 tab 标题行右侧，人机 / 竞技场页签隐藏；
> ⑥ 刷新 / 将池 / 快速加入 / 创建房间统一放在 **tab 控件下方、控件之外**，整排居右；
> ⑦ 世界聊天由右侧抽屉改为**气泡图标 + 自下向上弹出的小面板**（右上角向下箭头收起）；
> ⑧ 设置页改**左侧一列 tab + 右侧内容**；个人资料改**左侧分栏 tab**，**改密迁到设置页「账号安全」**。
> 旧「模式卡横排 / 人机一键路径 / 右下操作排 / 设置分组卡」表述全部作废。
>
> ★**第二轮精修（2026-11-13 用户逐条实测后定稿，代码已落地，本节为准）**：
> ⑨ 首页公告横幅**不再独占一行**，改贴左上玩家资料卡右侧、**同一行居顶**（`flat`，无外框）；横幅正文**每轮从右缘外进入**、匀速左移出左缘，满 `bannerRepeat` 轮后收起；**只认服务端 0x1023 定时推送，客户端启动不补发**；
> ⑩ 首页右侧玉牌由 5 枚收敛为 **4 枚**（对局录像 / 公告 / 排行榜 / 设置），**「退出登录」从首页删除**——账号操作（改密 / 切换服务器 / 退出登录 + 账号信息）**只在「设置 → 账号安全」一处**；
> ⑪ 大厅标题栏**再矮一档**（`0.042H` → 26–34dp），右侧两枚改为**纯图标按钮**（settings / home，不带文字），横幅**不画外框**且右界贴按钮组左侧只留 `gapMd`；
> ⑫ 大厅页签**按文案取宽**（文字宽 + 两侧 `gapXl`），不再等分剩余宽度——切人机 / 竞技场（筛选区隐藏）时**页签宽度恒定不跳变**；筛选区右缘间距 `gapSm` → `gapMd(12dp)`（2026-11-16 间距令牌调档后同为 12dp，搜索输入框不再贴边），搜索框宽度仍按「总预算 − 页签实宽」反算；
> ⑬ 公告页重做为**紧凑页头 + 左右双栏**（左列表 / 右详情，不再挂 `TopBar`、不再有底部按钮行）；排行榜「我的名次」由底部大横条压成**表头右上角一行小字**；**全站按钮统一四态**（含次按钮 hover 加亮描边）。★#190（2026-11-16 第五轮）：**菜单栏/页头按钮一律纯图标无文字**（设置/皮肤/返回/刷新等均 `GiltIconButton`），图标按钮 hover **禁上浮**（撞顶）但**必须 `SgsTooltip` 文字提示**（挂窗口顶层、300ms 延迟）。

**A. `ModeSelectPage`（登录后首页）**

```
全屏 InkScene 国风场景（自绘）
┌──────────────────────────────────────────────────────────────┐
│ ┌─────────────┐ ♪公告│〈标题〉｜〈滚动正文〉                  │  ← 顶部一行：资料卡 + 横幅
│ │ 头像 昵称    │                                              │     （横幅与卡片同排、居顶、无外框）
│ │ 积分 0       │                        ┌────────────────┐  │
│ │ 点击管理资料 ›│                        │ 对局录像 / 公告  │  │
│ └─────────────┘                        │ 排行榜 / 设置    │  │
│                                        └────────────────┘  │
│                    ┌──────────────┐     右侧竖排「玉牌」功能列 │
│                    │   身份局      │                          │
│                    │  3 个场次     │     大类入口居中          │
│                    └──────────────┘                          │
└──────────────────────────────────────────────────────────────┘
```

| 区域 | 内容 | 关键约束 |
|---|---|---|
| 顶部横幅 | `SgsMarqueeBar` **贴在玩家资料卡右侧、同一行、居顶**（`flat: true`：不画底板与外框）：喇叭图标 + 金色「公告」二字 + 竖分隔线 + 滚动正文；`0x1022` 推送只用小朱砂圆点提示 | ★**不再独占一行**、**不再有红色背景印章**、不再贴 StatusBar；★**只认 0x1023 服务端定时推送**（`gameClient.bannerText/bannerSeq`），客户端启动 / 进页**不补发、不读公告缓存**，无推送即不显示、不占位、不兜底欢迎语；点击进 `AnnouncePage`（公告页内容仍由 0x1020 主动拉取，属新闻语义）；★正文**每轮从右缘外进入**、匀速左移出左缘，满 `repeatCount` 轮收起；`0x1022` 只驱动公告页角标，不驱动横幅 |
| 个人中心卡 | 左上：圆形金环头像徽 + 昵称 + 积分 + 「点击管理资料 ›」+ 未设昵称红点；点击进 `ProfilePage`（4.5.3 C） | ★**卡内不再承载改密 / 账号 ID / 服务器 / 退出登录**（账号内容已全部收拢到设置页）；昵称 / 积分来自 `myNickname` / `myScore`，不编造等级 / 称号 / 胜率 |
| 大类大按钮 | 由 `0x1040` 返回的 `modes[]` 按 `SgsModeUiPolicy.categoryOf()`（`mode_ui.json` 的 `category`）**归并成大类**，**居中竖排**（大类名书法大字 + 「N 个场次」小字，`Column` 垂直堆叠）；点击 → 置 `lobbyCategory` + `selectedModeId`（该类首个场次，按 `order`）进 `ModeLobbyPage` | ★禁止硬编码模式；同一 `category` 合并为一枚按钮；未收到模式列表显示引导文案；`identity_arena` 等占位场次随页签进大厅占位面板，首页不设独立占位卡 |
| 右侧功能列 | 竖排 **4 枚** `SgsSideAction`「玉牌」按钮：**对局录像 / 公告 / 排行榜 / 设置**（贴右缘 `padX`、整列垂直居中） | ★**无音量按钮**（已并入设置）；★**无「退出登录」**——账号操作只在「设置 → 账号安全」一处（第二轮定稿），避免与资料页 / 设置页重复入口；录像走「先选文件 → 再进回放」（4.5.7）；点击分发走 `runAction(id)` 显式 switch，**模型零函数成员**（JS 数组作 Repeater 模型会丢函数，2026-11-12 实测）；副标题在 1024×640 下走省略号（文字列宽钉死为「玉牌内宽 − 图标徽 − 间距」） |

| 项 | 公式 / 实现 |
|---|---|
| 顶部一行 `topRow` | `anchors.top/left/right` + `padY/padX`，高 `Layout.profileBadgeH(H)`；**资料卡与横幅都是它的子项** |
| 顶部横幅 | `SgsMarqueeBar`：`left: profileCard.right + gapMd`、`right: topRow.right`、`top: topRow.top + gapXs`，高 `min(Layout.marqueeH, topRow.height)`，`flat: true` |
| 个人中心卡 | 宽 `Layout.profileCardW(W)`、高 = `topRow.height`，靠左；**与横幅同排**，不再与横幅上下叠放 |
| 功能列 | 按钮 `Layout.sideActionW(W) × sideActionH(H)`，间距 `sideActionGap(H)`，右缘 `padX`、垂直居中 |
| 大类入口 | `Layout.catBtnW(W) × catBtnH(H)`，间距 `catBtnGap(H)`，水平 + 垂直居中 |

**B. `ModeLobbyPage`（点大类大按钮后的大厅；2026-11-13 三次修订）**

```
模式主题背景（InkScene 按模式换笔触 + 模式名书法大字）
┌──────────────────────────────────────────────────────────────────────┐
│ ♪公告│〈滚动正文〉                              [⚙] [⌂]  ← 窄标题栏  │
├──────────────────────────────────────────────────────────────────────┤
│ ┌─ tab 控件（整体带边框，水平占满宽度）─────────────────────────────┐ │
│ │ [普通场][人机对战][竞技场]        [搜索框][🔍][□无密码][☑等待中] │ │
│ ├──────────────────────────────────────────────────────────────────┤ │
│ │ 房号 │ 房间名 │ 模式 │ 人数 │ 状态 │ 操作   ← 表头（无外框）      │ │
│ │  12  │ 房间A  │ 身份 │ 3/8  │等待中│ 加入 旁观                    │ │
│ │  …                                                                 │ │
│ │ 精确查询：……（查询结果单行状态段）                                │ │
│ └──────────────────────────────────────────────────────────────────┘ │
│ [💬]                              [刷新][将池][快速加入][创建房间]     │
│  ↑ 聊天气泡（居左）                    ↑ tab 之外、整排居右             │
└──────────────────────────────────────────────────────────────────────┘
```

| 区域 | 内容 | 关键约束 |
|---|---|---|
| 顶部窄标题栏 | `SgsTitleBar`：左侧滚动公告横幅（紧凑版 `SgsMarqueeBar`，`flat` 无外框；数据源 `gameClient.bannerText`，只认 0x1023 推送）+ 右侧**两枚纯图标按钮**「设置」（settings）「返回首页」（home），高 `Layout.titleBarH(H) = clamp(0.042H, 26, 34)` | ★**不再复用首页 TopBar**（无个人中心卡、无 5 枚功能图标、无页面大标题）；★右侧**不用文字按钮**（第二轮定稿：改自绘图标，可访问性名称仍走 `Accessible.name`）；★横幅右界 = 按钮组左侧 − `gapMd`（不再用比例上限，把右侧空白让给正文）；「返回首页」只清 `lobbyCategory` + `selectedModeId` 回 `ModeSelectPage`，**不退出登录、不断开连接**；「设置」进 `SettingsPage` |
| tab 控件外壳 | 一个 `Rectangle` 边框壳（`radius.sm` + 1dp `gold.dim` + `clip: true`），四边 anchored：上接标题栏、下接操作行、左右 `padX`；内部依次为**标题行 / 分隔线 / 内容面板** | ★用户定稿：「tab 页应该有个整体边框，里面的内容不要有外边框」——内容面板（房间表 / 人机 / 竞技场）**不得再各套一层 `GiltFrame`**（竞技场的占位主视觉卡除外，见 7.2）；tab 控件**水平占满屏幕宽度** |
| 页签 | `AppUi.lobbyCategory` 经 `SgsModeUiPolicy.modesOfCategory()` 展开，页签名走 `shortNameOf()`（`mode_ui.json` 的 `shortName`，**按 `order` 排序**）：**普通场**（房间表）/ **人机对战**（配置 + 开始，7.1.1）/ **竞技场**（`ArenaSoonPanel` 占位，7.2）。页签**按文案取宽**（`width = 文字 implicitWidth + 两侧 gapXl`，左对齐、不再等分拉伸），激活页签 `bgControl` 底 + 底部 3dp 朱砂条，页签之间有细竖分隔，hover 有 `goldDim` 半透明底（120ms） | ★页签完全数据驱动，禁止硬编码；★**页签宽度只与文案有关**——旧版令页签等分 `filterRow.x` 之前的剩余宽度，切到人机 / 竞技场（筛选区隐藏）时整排页签会跳宽（用户实测「自动缩放标题宽度」），现已成为回归锁（V6-30a）；★切页签必须同步 `AppUi.selectedModeId`（`activeTabModeId` 是对它的绑定），否则 `MatchPage` 取消 / 返回会跳回首个场次、建房白名单取错场次（功能等价性回归锁）；线上 `0x1040` 首见序与离线回落**两条分支同按 `order` 排序**（`sgs_qt.exe --dump-tabs` 乱序自检） |
| 公共筛选区 | 贴在**标题行右侧、相对 tab 右框线居右**：搜索框（占位「房间号 / 房间名」）+ **搜索图标按钮** + 「无密码」复选框 + 「等待中」复选框；控件间距 `gapLg(12dp)`；`visible: tabKind === "room"` | ★「只要是涉及建房间的 tab 都要用」→ 因此**从页签内容里移出**成公共控件；**人机对战 / 竞技场页签选中时整组隐藏**；搜索按输入内容自动分流：纯数字 = `queryRoom(id)` 精确查询、其它文本 = 房名 / category 本地过滤，**回车与点图标走同一函数 `applySearch()`**；★搜索框宽度 = `min(0.22W, (tabHead 宽 − 页签实宽 − 2·gapLg) − 固定段宽)`，固定段宽含 3 个 `gapLg`——旧版 4dp 间距让四个控件挤成一团，1024×640 下还会把「等待中」挤出右边界（V6-30b） |
| 房间表 | `roomList` 表格（**无外框**，表头行 + 分隔线 + 行）：房号 / 房名（解析 `label` 自定义名，**不透出 `;mode=` 子串**）/ 模式 / 人数 `current/max` / 状态 / 操作（「加入」+ 禁用态「旁观」）；`encrypted=true` 显**金锁徽**、`locked=true` 显**朱砂锁徽**；`state=0` 朱砂「等待中」、`state=1` / `locked=true` 显「游戏中 / 已锁定」且「加入」`disabled`；选中行 2dp `gold.bright` 描边 | ★「熟练度」列不实现（服务端无字段）；「旁观」置 `disabled` —— `allow_spectate` 可配但插件无旁观席位链路（S-11 / 14.7），补齐前不做假入口；排序与筛选**本地做**，不加协议 |
| 筛选语义 | 「等待中」= 隐藏 `state=1` / `locked` 行；「无密码」= 隐藏 `encrypted=true` 行 | ★两个复选框互相独立、可同时勾选（AND）；服务端无「密码」字段以外的新增协议；`0x1022` 类推送不触发重排 |
| 查询结果状态段 | 内容区底部单行：`查询结果 · 等待中/游戏中 · 聊天开/关 · 旁观开/关 · 座位 N`；未查询时显示操作提示 | 精确查询回执 `roomQueried(ok, code, info)` 只更新本行，**失败不跳页**、给中文提示 |
| 操作行（tab 之外） | 页面底部一行：**左侧**聊天气泡图标按钮；**右侧**按顺序「刷新 / 将池 / 快速加入 / 创建房间」 | ★「这些按钮统一放在 tab 控件下面，位于 tab 控件之外，所有按钮按顺序居右排布」；刷新 / 快速加入 / 创建房间**仅普通场可见**（人机 / 竞技场下无列表可刷、无房可建，不放假按钮）；将池在两个页签都有意义，恒显 |
| 建房 / 快速加入语义 | 建房（`CreateRoomDialog`，6.2）、快速加入（`quickJoin("sanguosha_identity")`） | ★快速加入参数是**框架 category**，不是 `label`、不能传空串——框架 `RoomEngine::quick_join` 按 `r->category() != category` 精确匹配，只选非满 / 非加密 / 未锁 / PREPARING 房；**无合适房间返回 `RoomNotFound(2001)`，不自动建房**，UI 弹「暂无可加入的房间，是否创建房间？」并提供「建立房间」直达（C-08 / V6-23）；建房人数由 `min_seats/max_seats` 驱动，禁止硬编码 3–8 |
| 世界聊天 | tab 下方**居左的气泡图标**（`GiltIconButton.iconId = "chat"`）；点击 → 面板**自下向上弹出**（`Layout.chatPopupW/H`，刻意不大、不压房间表），右上角**向下箭头**（`iconId = "collapse"`）收起、还原为图标 | ★不再用右侧抽屉（`SgsDrawer`）；上滑动画只用 opacity + 闭合态常量位移，**禁止 Behavior-on-binding 的几何动画**（窗口 resize 会重放残影，2026-11-12 `SgsDrawer` 实测教训）；频道口径仍是 `__world__`（5.5.3），复用 `ChatListModel`；★2026-11-14 复审补正：本面板是**世界频道**，不受房间 `allow_chat` 约束（原写「`allow_chat=false` 时输入行隐藏、列表只读」与 5.5.3「世界 tab 不受房间配置影响」直接冲突），该开关只作用于房间 / 对局页的房间 tab |

**要点**：首页与模式大厅**都不轮询**——模式列表进 `ModeSelectPage` 拉一次缓存，房间列表进 `ModeLobbyPage` 拉一次 + 手动刷新；公告 / 排行仅在进入对应页或手动刷新时拉取。

**C. `ProfilePage` 玩家资料（2026-11-13 按行业标准重做；第二轮再收敛为 2 个 tab）**

> ★用户评审：旧版把「资料卡 + 改密表单」硬塞成左右两栏，控件布局不合理。行业里**玩家资料是展示与装扮维度的多栏面板**，左侧一列 tab、右侧内容。
> ★★**评审结论：修改密码不属于玩家资料**。改密属「账号与安全」，已迁到设置页「账号安全」tab（见 D / 5.3）。
> ★★**第二轮定稿（用户：「账号有关的内容全删，只在一处」）**：本页原第 3 个 tab「账号」**整体删除**，`基本资料` 里的**账号 ID 一并删除**；本页只剩「展示」职责，页面底部保留一句指路文案（「账号与安全（改密 / 切换服务器 / 退出登录）统一在『设置 → 账号安全』」），避免用户找不到入口。旧 `AppUi.profileTab === "account"` 进页面时**回落 `"profile"`**，不留无选中态。

| 分栏 tab | 内容 | 约束 |
|---|---|---|
| 基本资料 | 圆形金环头像徽 + 昵称 + 积分 + 「修改昵称」（`changeNickname()`）+ 一行「只展示服务端下发字段 / 账号操作去设置」说明 | ★等级 / 称号 / 胜率协议未下发，**不编造、不做灰色占位数字**；★**不出现账号 ID / 服务器 / 切换服务器 / 退出登录**（账号内容唯一处在设置页） |
| 战绩 | 仅列协议真有的维度：积分（有值）、对局场次 / 胜率（显式标「协议未下发」）+ 「查看排行榜」跳转 | 不做本地推算（禁止用积分反推胜率） |

**D. `SettingsPage` 设置（2026-11-13 按行业标准重做）**

> ★用户评审：旧版是「一列分组卡纵向滚动」，不符合专业游戏设置界面。行业标准是**左侧一列 tab + 右侧内容区**（Steam / 各大网游一致）。

| 分栏 tab | 内容 | 约束 |
|---|---|---|
| 音频 | 全部静音开关 + 背景音乐 / 音效 / 语音三条滑块（即时生效、显示百分比） | ★三组音量由**首页音量按钮移入本 tab**（用户定稿）；滑块宽度不依赖 `Row` 自身宽度（避免绑定环） |
| 画面 | 当前主题 + 主题预览色块 + 主题下拉（`SgsTheme.loadTheme` 即时换肤）+ 减少动效开关 + 视口与缩放因子说明 + `SGS_ART_DIR` 外部皮肤说明 | 换肤不重启、不重建对局（3.8.7） |
| 录像 | 开局自动录制开关 + 录像目录（`recordDir()`）+ 「打开录像列表」 | 录制落盘目录为运行时 `replays/`；查看走 4.5.7 的「先选文件」链路 |
| 连接 | 当前服务器 + 连接状态 + 用户态配置路径 + 「重新读取配置」「切换服务器」 | ★**心跳间隔与超时不提供任何 UI 覆盖项**（连禁用态都不给，12.2 配置一致性红线） |
| 账号安全 | **① 账号信息**（账号 / 积分 / 账号 ID / 服务器，键值四行，行高 `body×1.55`）；**② 修改密码**（旧密码 / 新密码 / 确认密码 +「确认修改」+ 失败码说明）；**③ 会话**（切换服务器 / 退出登录） | ★**账号与安全的唯一承载处**：首页与玩家资料页都不再放这些入口（第二轮定稿）；改密走框架 0x0016，**成功后服务端吊销 token 并关闭连接 → 必须重登**（F-06）；**对局中禁止改密**（2.2）；密码规则由服务端校验，客户端不做本地强度判断（避免两套规则）；★**改密表单必须走标准窗体布局**：标签列宽按字号反算（`font.body × 4.9`，容得下「确认密码」四个字）+ 标签 `elide` 兜底 + 输入框固定上限宽（`min(0.62·列宽, gapXl×21)`）——旧版标签宽 `52dp` 装不下 4 个字，文字直接画到右侧输入框上（用户实测）；账号 ID 只在切到本 tab 时 `queryProfile(0)` 拉一次，不轮询 |

> 选中 tab 唯一真源 = `AppUi.settingsTab`（默认 `connection`），资料页「前往设置 · 账号安全」靠它直接落到指定 tab；`resetLocalState()` 会把它复位。

#### 4.5.4 `RoomPage` 房间页（普通场等待玩家）

**定位**：身份局普通场从「建房 / 加入成功」到房主点「开始游戏」之间的等待页；PVE 无此页（7.1）。页面几何走 4.5 的非对局页公式与 `SgsTheme.dp()`，**禁止写死 px**；窗口变化按公式重排，不整体等比拉伸。

```
┌──────────────────────────────────────────────────────────────────────┐
│ RoomTitleBar（6.3.1）：〔公告滚动横幅〕            〔设置〕〔返回〕│ titleBarH
├────────────────────────────────────────────┬─────────────────────────┤
│ SeatTablePanel（seat_count 个固定槽位）      │ 右栏 sideW（gapXl 间隙）│
│  座位卡：头像占位 / 昵称 / 准备态 / 房主冠 /  │ ┌ 房间信息（只读）  ┐  │
│  在线点 / 同 IP 角标 / 踢人（仅房主·非己）  │ │ 含用将用牌（并入）│  │
│  空位虚线占位「等待玩家」                   │ ├ 聊天框 房间/世界 ┤  │
│                                            │ └                   ┘  │
├────────────────────────────────────────────┴─────────────────────────┤
│ 底部条：全员就绪横幅 / 准备·取消准备 / 开始游戏(房主)〔主操作恒在右端〕   │ actionH
└──────────────────────────────────────────────────────────────────────┘
```

> ★2026-11-15 定稿（用户三轮实测）：顶部**不再有独立信息行**。旧版 `panels/TopBar.qml` 与 `RoomInfoBar` 整行删除，身份信息并入与大厅同构的窄标题栏 `panels/RoomTitleBar.qml`；底部条只留准备 / 开始（主操作恒在右端）。**第三轮修订**：标题栏右侧由「齿轮 + home 图标」改为**唯一一枚带文字的「离开房间」按钮**——home 图标在大厅固定表示「返回首页」，房间页复用会产生同图标两义；齿轮点击只闪一下右栏（配置卡本就常驻）属无作用假入口，一并删除。
> ★**2026-11-16 第三轮再修订（本条为准，推翻上段按钮形态）**：标题栏与大厅**完全同构同功能**——左侧改回公告横幅 `SgsMarqueeBar`（房间信息全部落右栏只读信息卡），右侧 = 「设置」图标（真实导航 `openSubPage(settings)`）+「**返回**」文字按钮（`primary:false`+`danger:true`）。「返回」= **回前一页面**（离房后路由自然回落模式大厅），与大厅 home 图标（绝对「回首页」）外观与语义双重区分；**房间参数创建后只读不可再改**（原 cfgCard 编辑控件全撤）；用将用牌并入只读信息卡。逐项处置与「信息唯一来源」表见 **6.3.1**。

| 区域 | 几何公式（W×H 视口） | 基准 1280×800 |
|---|---|---|
| 安全边距 / 间距 | `margin = clamp(round(0.06·W), 48, 120)`；`gap = clamp(round(0.012·W), 12, 20)` | 77 / 15 |
| `RoomTitleBar` | 整行，高 `titleBarH = clamp(round(0.042·H), 26, 34)`（与大厅 `SgsTitleBar` **同一公式**） | 1280 × 34 |
| 右栏 | `sideW = clamp(round(0.24·W), 240, 340)` | 307 |
| 座位区 | `seatAreaW = W - 2·margin - sideW - colGap`（★2026-11-16：座位区与右栏之间 `colGap = SgsTheme.size("gapXl")` = 24dp 呼吸间隙，用户实测「没有间隙，布局不合理」后定稿）；`seatAreaH = H - titleBarH - actionH - 2·pad`，`pad = clamp(round(0.02·H), 12, 24)`；**右栏与座位区等高**（`sideAreaH = seatAreaH`） | 804 × 670 |
| 座位网格 | `cols = 2(≤4人) / 3(5–6人) / 4(7–8人)`；`rows = ceil(seat_count/cols)`；`gapSeat = clamp(round(0.012·W), 10, 18)`；`cardW = clamp((seatAreaW-(cols-1)·gapSeat)/cols, 120, 220)`；`cardH = clamp((seatAreaH-(rows-1)·gapSeat)/rows, 84, 140)`；整组在座位区内居中 | 8 人 4×2 → 190 × 140 |
| 右栏两段 | `infoH = min(max(cfgH, 内容高+边距), max(cfgH, 0.62·seatAreaH))`（只读信息卡，下限沿用 `cfgH = clamp(round(0.30·seatAreaH), 120, 200)`）；`chatH = max(150, seatAreaH - infoH - gap)`（2026-11-16：packCard 并入信息卡，右栏由三段改两段） | 198 / 340 |
| 底部条 | 整行 `W-2·margin`，高 `actionH = clamp(round(0.075·H), 48, 72)` | 1126 × 60 |

| 要点 | 约束 |
|---|---|
| 座位槽数 | 按 `roomInfo.max_players` / `seat_count` 渲染**固定槽位**，空位显「等待玩家」占位（人数变化不跳动）；座位卡字段见 6.3 F-14 |
| 座位卡内部布局（对标官方等待房） | 卡内自上而下：① 顶行「**N 号位**」汉字位次 + 房主金冠 + AI 徽 + 在线绿点；② 中部**玩家头像占位**（浅色底 + 暗黑人形半身剪影，方形 1:1，★等待页尚未选将，**不是武将立绘**、不加载 `heroes/**`、不用 `r_h=3:4`，零位图）+ 昵称（超长省略）；③ 底部就绪态（朱砂「未准备」/ 金色「已准备」+ 勾）；④ 头像区右下 `ReadySeal` 朱砂「准」字印章（仅已准备）；⑤ 右上踢人小按钮（仅房主·非己，`danger` 描边，命中区恒定 ≥24dp，与点击整卡查资料不重叠）；⑥ **头像区之上**叠「同 IP」朱砂条（C-09 达标态）；⑦ 底缘 `PrepareDeadlineBar`（未准备座位，6.3.2）。空位卡 = 虚线金框 + **半透明暗黑人形剪影** + 「等待玩家」居中 + 位次小字，不显就绪 / 倒计时 / 踢人 / 准备印章 |
| 房主专属控件 | 「开始游戏」仅 `isOwner` 为真时显示；★2026-11-16：**房间参数创建后只读**，「应用配置」与三个配置项编辑控件全部删除（见「配置面板」行）；**踢人按钮在非己座位卡右上**（房主可见），底部条**不放踢人**（与 6.3 F-17 统一）；自己座位隐藏踢人（服务端回 `2016`） |
| 开始按钮 | `allReady && players.count() >= seat_count` 时启用；不满员点开始回 `2015` 时明确提示；终检失败 `10020` 提示中文原因 |
| 全员就绪横幅 | `allReady` 时底部条上方显书法金字「全员就绪，房主可开始游戏」+ 2 层半透明金矩形 `opacity` 呼吸（3.7.4 性能红线，零 `Glow` / `Blur` / 位图）；★与下方 `PendingReadyBanner` **互斥**，同一时刻只显一条 |
| 未准备红色警示 `PendingReadyBanner` | 已入座 ≥2 且 `!allReady`（尤其**仅剩 1 人未准备**时强制显）→ 底部条上方显**朱砂底 + 米黄书法字**「尚有 N 人未准备 · **剩余 M 秒后将被请离房间**」+ 1dp `gold` 边 + 2 层半透明朱砂矩形慢速 `opacity` 呼吸；`M` 取所有未准备座位 `prepareRemainingMs` 最小值；`allReady` 或无人可等时立即隐去并切换金色横幅。★归零处置按 6.3.2：请离该玩家（含房主）、座位恢复空位、房间继续等待；房主被请离时 `OwnerChanged` 后下一人自动接任房主（**D-03 / S-19**）；**房间仅 0 人或 PREPARING 超时才由框架自然解散** |
| 房间信息卡（只读） | ★2026-11-16 用户红线：**房主在创建时设房间参数，创建完后不可再改**——原「房间配置」`cfgCard` 的 `play_time_sec` / `allow_chat` / `allow_spectate` 编辑控件与「应用配置」按钮全部撤除，右栏唯一落点是只读「房间信息」`infoCard`（页头「房间信息」+「只读」角标）：房名（去 `;mode=`）/ 房号（点击复制）/ 模式·人数 / 房主金「主」徽+昵称 / 状态 / 座位 N（锁定）·出牌时长 / 聊天·旁观允许态 / 用将 / 用牌 / 数据源标注。服务端 `0x1046` 通道保留（S-13 建房参数落地兼容），但 UI 不再暴露任何编辑入口 |
| 用将 / 用牌（并入信息卡） | ★2026-11-16：**不再单独成框**（独立 `packCard` 与 `PackPanel` 弹层删除），用将 / 用牌（包名 + 张数 + 数据来源标注）直接并入右栏只读「房间信息」`infoCard` 末段；数据与降级口径见 6.3.1；不做点将 / 禁将 / 选包编辑（**普通场由服务器统一分配，管理员在 `sanguosha_rooms.json` 设定，6.1.0 / 6.2；人机对战另见 7.1**） |
| 聊天框 | 单框 + `[房间 / 世界]` tab + 消息列表 + 输入行（tab 32dp、输入 40dp、列表余量）；频道串 `room:<roomId>` / `__world__` 走 5.5 权威口径；`allow_chat=false` 隐藏输入行、列表只读 + 「本房已关闭聊天」，世界 tab 不受影响；未读红点 / 自动滚到底 / 空串与冷却禁用发送 |
| 玩家信息 | **单击座位卡**（避开踢人按钮）→ `queryProfile(playerId)` → `profileReceived` 弹 `PlayerInfoCard`（`GiltFrame` 浮层，`bg.panel` + 1dp `gold` + `radius.md`）：昵称 / `score` 积分 / `stats`（按实际解析字段逐项展示）/ 位次 / 房主与准备态；★浮层根 `Item` 必须 `anchors.fill: parent` 铺满 `InfoCardLayer` 容器——缺了它根 Item 0×0，内部 `GiltFrame{centerIn}` 高度被 `min(implicit, 0)` 压成 0，呈现为「跑偏左上角 + 无边框无背景 + 被截断」（2026-11-16 实测缺陷回归锁）；**只展示服务端实际返回的字段**，不编造等级、称号、胜率、文功武勋；查询中显加载态，失败显昵称 + 「资料暂不可用」Toast，不弹空白框；点击卡外或 ESC 关闭（4.5.4 与 8.2.5 同源浮层纪律） |
| 未准备倒计时 | 每个未准备座位底缘 `PrepareDeadlineBar`，随 **S-14 广播**的 `remaining_ms` 收缩、<25% 转朱砂、**显「N s」全场可见**（官方标准 / D-02）；剩余 <25% 时**整卡 2dp 朱砂描边 + 慢速呼吸**（状态矩阵「临界未准备」行）。`RoomTimerPush.remaining_ms=0`、`setReady(true)` 成功或离座即清条。补丁合流前为临时参考态（6.3.2） |
| 同 IP | **达标态**：`players[].sameIpWith`（C-09）驱动，在**玩家图片（头像区）之上**叠朱砂「同 IP」条，官方形态；**临时降级**（并行开发期）：仅显房间级「存在同 IP 玩家」提示条，不指向具体座位。C-09 为第 6 章 P0 必做，不得以降级态交付（6.3.1 / V6-20 / V6-26） |
| 离开 | ★2026-11-16：唯一入口 = 标题栏右侧「**返回**」文字 `GiltButton`（`primary:false` + `danger:true`；语义 = **回前一页面**，离房后由 route.js 的 `inRoom` 退位自然回落模式大厅；★不使用 home 图标——该图标全客户端唯一语义是「返回首页」，见 6.3.1「按钮语义唯一性」；退出动作必须带可见文字，红线②）。非对局中直接 `leaveRoom()`；对局中（`inGame`）先弹 `Confirm`「对局进行中，离开将判逃跑并影响战绩」→ 确认才 `leaveRoom()`。★`leaveRoom()` 必须**双重幂等**：不在房间/不在对局时不发请求、请求在途时不重发；服务端回 `2006 NotInRoom` 时按「房间已不存在」收口（`resetRoomState()` + `roomDismissed()`），**不再弹错误**——框架的 PREPARING 5 分钟超时会自然解散房间且不推 `dismissal`，客户端会停在幽灵房间页 |
| 刷新 | `roomConfigUpdated` / `OwnerChanged` / `SameIpMark` / `PlayerJoin` / `PlayerReady` 的事件刷新纪律统一按 6.3.1 |
| 入座反馈（玩家加入后的样式） | `PlayerJoin` → 空位卡的**半透明人形剪影 `opacity 0.22→1` 翻亮**（同源图形，不换图、不闪白屏）+ 虚线框转 1dp 实金框 + `scale 0.96→1` + 昵称淡入 + 就绪行显朱砂「未准备」+ 战报 / 系统播报行「XXX 进入房间」+ 走 3.9 现有 UI 提示音通道，**240ms**（零位图、零新增音频 id）；`PlayerLeave` 反向清槽（剪影退回 0.22、金框转虚线、清昵称与就绪行），已就座卡片位置不跳动 |
| 右下角主操作区 | 底部条**右端**固定为本人「准备 / 取消准备」与房主「开始游戏」（`GiltButton` `action.primary`）；★2026-11-15 定稿：**左端不再放任何按钮**——「返回」唯一入口在标题栏右侧，房间参数只读无设置入口（6.3.1），主操作恒在右端，几何仍按 `actionH` 公式，零写死 px |

**座位卡内部锚定（归一化坐标，相对 `cardW × cardH`；所有尺寸由 4.5.4 几何公式派生，零写死 px）**

| 段 | 归一化位置 `(x,y,w,h)` | 内容 | 样式令牌 / 交互 |
|---|---|---|---|
| 卡底 | `(0,0,1,1)` | — | `color.bg.panel` + 1dp `color.gold.dim` + `radius.md`；本人卡 2dp `color.gold.bright`；空位改虚线 `color.gold.dim` + `color.overlay.dark` |
| 顶行 | `(0.03,0.03,0.94,0.17)` | 左：「**N 号位**」汉字位次（`SgsSeat.cn(seat+1)`）；中：房主金冠 / AI 徽；右：在线绿点（**本人卡时绿点再左让出「我」角标宽度**，见下一行） | `font.title` 12sp 金；徽章 `color.gold.bright` / `color.semantic.online`；三段不重叠 |
| 「我」角标 | `(0.84,0.03,0.13,0.13)` **右上角** | 仅本人卡：朱砂胶囊「我」字（`color.cinnabar` 底 + 1dp `gold.bright` 边 + 米黄 10sp） | ★**不占左上角**——左上角是汉字位次，两者同槽会把位次首字压掉（读成「我」号位）；若改为「位次右移让位」，窄卡（1024 八人局卡宽 ≈153dp）上又会撞到居中的房主「冠」（读成「一号位冠」）。右上角与踢人按钮同槽，而本人卡**永不渲染踢人**，两者互斥不遮挡；`z` 高于卡内元素 |
| 头像区 | `(0.28,0.22,0.44,0.46)` | **玩家头像占位**：程序自绘浅色底 + 正中暗黑人形半身剪影，方形 `1:1` 归一化；★等待页**尚未选将**，此处不是武将立绘，**不加载 `images/heroes/**`、不套用 `r_h=3:4`、不做源图裁剪**（3.6 白名单只有武将图与卡牌图两类） | `color.bg.art.placeholder` + 1dp `color.gold.dim` + `radius.sm`；**零位图依赖**，无图布局零跳动；与空位剪影同源，`opacity` 区分 |
| 昵称行 | `(0.03,0.70,0.94,0.12)` | 昵称，超长省略号 | `font.body` 11sp 米黄居中；`js/format.js` 纯展示截断 |
| 就绪行 | `(0.03,0.83,0.94,0.12)` | 「未准备」/「已准备 ✓」 | 朱砂 `color.semantic.danger` / 金 `color.gold.bright`，10sp；已准备时另见 `ReadySeal` |
| 准备印章 `ReadySeal` | `(0.50,0.56,0.22,0.12)`（叠在**头像区之内**右下） | 仅 `ready=true`：自绘朱砂「准」字印章（复用 3.8.8 `SealTag`）+ `gold.bright` 勾边 + 圆形金勾徽 | 朱砂底 + 米黄 10sp 书法字；`radius.pill`；未准备 / 空位不显；零位图 |
| 倒计时条 `PrepareDeadlineBar` | `(0.03,0.955,0.94,0.025)` | 随 `RoomTimerPush.remaining_ms` 收缩、显「N s」 | 轨道 `color.bg.control`、滑块 `color.gold`；<25% 转 `color.semantic.danger`；6.3.2 |
| 踢人按钮 | `(0.82,0.03,0.15,0.15)` 右上 | 仅房主·非己座位 | `color.semantic.danger` 1dp 描边 + `radius.pill`；命中区恒定 ≥24dp，**按下不缩尺寸**；与整卡点击查资料命中区不重叠 |
| 同 IP 标记（叠在玩家图片上） | `(0.28,0.22,0.44,0.10)`（**头像区上沿覆盖**，与 `ReadySeal` 分居上下不重叠） | `players[].sameIpWith` 非空（C-09 达标态） | 朱砂半透底 + 米黄「同 IP」小字横条，覆盖在头像图之上；补齐前只显房间级提示条（临时降级） |
| 空位卡 | `(0,0,1,1)` | **半透明暗黑人形剪影**（`opacity 0.22`，与入座后同一图形同源）居中于头像区 + 「等待玩家」+ 位次小字 | 虚线 `color.gold.dim` + `color.overlay.dark` 半透底；**不显**就绪 / 倒计时 / 踢人 / `ReadySeal` / 同 IP 标记；点击整卡不弹资料 |

**官方形态对标与等价实现（★游卡《三国杀 Online》十周年版本）**

| 维度 | 官方十周年桌面端房间等待页 | 本工程定稿 | 结论 |
|---|---|---|---|
| **座位形态** | **8 人身份局 = 2 行 × 4 框**（上排 4 个、下排 4 个），每个框是一个座位；3–7 人按人数铺满框位 | `cols = 2(≤4人) / 3(5–6人) / 4(7–8人)`、`rows = ceil(seat_count/cols)` → **8 人局正好 4×2 两行各 4 框**，从左上到右下逐行填充 | ★**几何 1:1 对齐**，无需变更；官方全屏手绘桌案属位图白名单外的背景大图（3.6 不放宽），以 `InkScene` 自绘水墨 + `GiltFrame` 牌匾 + 金色座位卡替代，**不伪造可点击的桌案** |
| **空位** | 空座位框 + 虚化人形 / 空椅占位 + 「等待玩家」 | 虚线金框 + **半透明暗黑人形剪影 `opacity 0.22`** + 「等待玩家」+ 位次小字 | 一致（程序自绘，零位图） |
| **玩家加入** | 空位 → 头像亮起 + 昵称 + 「未准备」，房间广播「XXX 进入房间」 | **同一剪影 `opacity 0.22→1` 翻亮** + 虚线转实金框 + 昵称淡入 + 朱砂「未准备」+ 系统播报行 + 现有 UI 提示音，240ms | 一致（同源图形过渡，不换图、不闪白屏） |
| 位次 | 1…N 号位，官方逆时针座次 | 汉字「N 号位」+ 与 8.1.2 一致的座次语义 | 一致 |
| **准备图标** | 玩家准备后**头像上叠准备印章 / 勾徽** | 头像区右下 `ReadySeal` 朱砂「准」字印章 + 就绪行金「已准备 ✓」+ 金框 + 金 8% 叠层 | 一致（自绘印章，零位图） |
| **同 IP 检测** | **在玩家图片上标记** | 达标态：`players[].sameIpWith` 驱动，朱砂「同 IP」条**叠在头像区之上**；临时降级：房间级提示条 | 达标态一致；C-09 第 6 章 P0 必做，不以降级态交付 |
| **未准备倒计时** | 其余人已准备、仅剩某人未准备时，显**红色倒计时提醒**；**归零即把该玩家请离（踢掉）、座位恢复空位、房间继续等待**；未准备者是房主时同样请离，下一人自动成为房主 | `PendingReadyBanner` 朱砂底 + 米黄书法字「尚有 N 人未准备 · 剩余 M 秒后将被请离房间」+ 未准备座位底缘 `PrepareDeadlineBar` 显「N s」+ 临界整卡 2dp 朱砂红框呼吸；归零后该卡 240ms 反向清槽 + 战报「XXX 已被请离，等待新玩家加入」（房主场景追加「N 号位接任房主」）+ `OwnerChanged` 后金冠 / 踢人 / 开始按钮即时切换 | 一致；当前插件在「目标不响应」兜底分支会主动 `dismissRoom` 解散整个房间，登记 **D-03 / S-19** 删除该分支（6.3.2）；**主框架已具备单人离场 / 房主转移 / 空房与超时自然解散，零修改** |
| 准备 / 开始 | **右下角「准备」**；全员准备后房主点「开始游戏」 | 底部条右端主操作区（本人准备 / 房主开始），左端设置 / 离开；金色全员就绪横幅与红色警示横幅**互斥** | 位置语义对齐官方右下角 |
| 房主 / 请离 | 房主冠标，可请离玩家 | 顶行金冠 + 非己座位卡右上踢人（`danger` 描边） | 一致 |
| 旁观 / 换座 | 房间内可切旁观视角；未准备可换座 | **不提供入口**：旁观席位链路待 **S-11**；换座为**插件当前未实现**（**S-18**，主框架 `metadata` / 插件自定义消息管道具备，框架零修改） | 不做点不动的假入口（1.3.1 能力边界） |
| 配色 / 样式 | 暖褐做旧纸 + 古铜金 + 朱砂，牌匾标题、回纹金框、书法字 | `SgsTheme` 单 JSON + 3.8.6 `RoomPage` 行 + 3.8.8 九构件 | 一致 |

★**当前实现唯一**：等待页座位区 = **官方桌面端 4×2 网格**（4.5.4 几何表，`cols/rows` 公式按人数自适应），卡片内部锚定与状态矩阵按本节两表；对局页中央区 = 8.1.2 官方分区环（只排 `N−1` 个他人座位，本人在 `UserArea`）。两者**几何独立、不互相引用坐标**，但位次语义一致（1…N 号位、官方逆时针），坐下 → 开局**不换号**。★**几何即定稿**：不设置围桌形态切换，也不为对局页分区环预留坐标映射。

**座次与排列**：等待页按 `seat 0…N-1 → 1…N 号位` 顺序，网格依 4.5.4 的 `cols/rows` 公式**从左上到右下逐行填充**；`seat` 取自 `PlayerListModel`，不按昵称 / `playerId` 排序。人数变化只填槽或清槽，已就座卡片位置**不跳动**。

**座位卡状态与样式矩阵**

| 状态 | 卡边框 | 底 | 就绪行 | 倒计时条 | 交互 |
|---|---|---|---|---|---|
| 空位 | 虚线 `gold.dim` | `overlay.dark` | — | — | 不可点 |
| 已入座·未准备 | 1dp `gold.dim`；`remaining_ms < 25%·total_ms` 时转 **2dp `semantic.danger` + 慢速 `opacity` 呼吸** | `bg.panel` | 朱砂「未准备」 | 收缩 + 显秒数（S-14 达标态） | 单击查资料；房主可踢；无 `ReadySeal` |
| 已准备 | 1dp `gold.bright` | `bg.panel` + 金 8% 叠层 | 金「已准备 ✓」+ **头像区右下 `ReadySeal` 朱砂「准」印章** | 清条 | 同上 |
| 临界未准备（仅剩 1 人未准备） | 2dp `semantic.danger` | `bg.panel` + 朱砂 6% 叠层 | 朱砂「未准备」 | 收缩 + 显「N s」 | 座位区上方同步显 `PendingReadyBanner` 红色警示横幅 |
| 倒计时归零（达标态） | 朱砂 → 虚线 `gold.dim` | `overlay.dark` 半透底 | 清空 | 清条 | 同一剪影退回 `opacity 0.22`、清昵称 / 就绪行 / `ReadySeal` / 同 IP 标记，240ms 反向清槽；**房间不跳页、其余座位不动**；若被请离者是房主，`OwnerChanged(evt=7)` 后新房主金冠 / 非己踢人入口 / 开始按钮即时切换（6.3.2 / V6-28） |
| 本人 | 2dp `gold.bright` + 「我」角标 | `bg.panel` | 按自身 `ready` | 按自身 `ready` | 无踢人；整卡查资料 |
| 房主 | 同上 + 顶行金冠 | `bg.panel` | 按自身 `ready` | — | 他人卡显踢人 |
| 离线 | 1dp `semantic.disabled` | 降饱和 55% | 灰「离线」 | 掉线宽限条（6.3.2） | 「重连中 N s」+ 朱砂描边 |
| hover | 上浮 `4dp` + `gold` 1dp | 明度 +10% | — | — | `120ms` 纯属性动画（3.7.4 性能红线）；按下不缩尺寸、命中区恒定 |

#### 4.5.5 `GamePage` 对局页（布局黄金约束）

> **本节定位**：本节给出身份局对局主界面（房主点「开始游戏」后）的**页面级几何**——四区划分、视口自适应公式、菜单栏、层级与红线。中央区座位算法与武将卡内部布局见 8.1 / 8.2，用户区各列控件见 8.4.1 / 8.5.1 / 8.8.1，聊天区两框见 5.5，样式令牌见 3.8.5，全局自适应纪律见 11.4。PVE 对局与 `ReplayPage` 复用同一套四区与座位组件（4.5.7 / 12.1），只替换数据源与顶部控制条。

```
┌──────────────────────────────────────────────────────────┐
│ MenuBar  左：公告滚动横幅        右：设置 / 皮肤 / 退出（★#190 纯图标 + tooltip）│  menuH
├───────────────────────────────────────────┬──────────────┤
│ CenterArea（弹性，占剩余宽度）              │ ChatArea     │
│  牌局信息条 / AOE 队列 / 座位环 3–8 人      │ 身份构成条   │
│  ★中央表演区 stage（给牌的处理区，不可遮挡）│ 出牌记录框   │
│  六段阶段进度条 / Ask 浮层 + 倒计时          │ 聊天框(tab)  │
├───────────────────────────────────────────┴──────────────┤
│ UserArea（独占整行）                                      │  userH
│ 装备栏 │ 手牌区(弹性) │ 本人武将框 │ 托管 + 确定/取消/结束 │
└──────────────────────────────────────────────────────────┘
```

**视口、断点与缩放**

| 项 | 取值 / 公式 | 说明 |
|---|---|---|
| 设计基准视口 | **1280 × 800** 逻辑像素 | 与 F-51、11.4、V11-5 一致 |
| 最小可用视口 | **1024 × 640** | 低于此值显示"分辨率过低"提示层，但界面仍可操作，不崩溃、不裁掉手牌 |
| 缩放因子 | `s = clamp(min(W/1280, H/800), 0.80, 1.60)` | 仅用于**字号、描边、圆角、图标**等 `SgsTheme.dp(x)` 尺寸 |
| 区域几何 | **按比例 + clamp 重新分配**，不随 `s` 整体缩放 | 四区宽度/高度是视口的百分比，剩余弹性空间全部给中央区域与手牌区 |
| 宽高比保护 | `W/H > 2.0`：中央区左右各留 `letterbox = (W - 2.0·H)/2`；`W/H < 1.25`：中央区高度压缩，座位切 2 排降级布局 | 防止超宽屏把座位拉成一条线、超窄屏把座位压重叠 |

**断点表**

| 条件 | 调整 |
|---|---|
| `W < 1100` | `chatW` 按 `clamp(round(0.20·W), 220, 300)` 取下限 **220dp**（★2026-11-14 复审补正：原写 200dp，与本节算例的 220 及 `layout.js::chatW` 实现不一致）；身份标签缩到 20×20dp、间距 3dp；出牌记录框字号降一级 |
| `H < 700` | `userH` 下限降到 180dp；手牌卡高 ≤ `0.72·userH`；`MenuBar` 取 32dp |
| `W ≥ 1800` | `chatW` 取上限 300dp；`stageW` 取上限 420dp；中央区多出的宽度分配给 `letterbox` 与座位间距 |
| `SgsTheme.reduceMotion == true` | 只影响动效，不改变任何几何（3.8.3） |

**四区几何公式**

```
W, H = ApplicationWindow 内容区宽高（不含系统标题栏）
menuH   = clamp(round(0.055·H), 32, 56)
userH   = clamp(round(0.30·H),  190, 300)
chatW   = clamp(round(0.20·W),  220, 300)
centerW = W - chatW
centerH = H - menuH - userH

MenuBar   : (0, 0,          W,        menuH)
CenterArea: (0, menuH,      centerW,  centerH)
ChatArea  : (centerW, menuH, chatW,   centerH)
UserArea  : (0, H - userH,  W,        userH)     ← 独占整行，横跨含聊天区在内的全宽
```

| 区域 | 宽 | 高 | 1280×800 基准值 |
|---|---|---|---|
| 菜单栏 `MenuBar` | `W` | `menuH` | 1280 × **44** |
| 中央区域 `CenterArea` | `centerW = W - chatW` | `centerH = H - menuH - userH` | **1024 × 516** |
| 聊天区域 `ChatArea` | `chatW` | `centerH` | **256 × 516** |
| 用户区域 `UserArea` | `W` | `userH` | 1280 × **240** |

**四档视口算例**

| 视口 | menuH | userH | chatW | centerW | centerH |
|---|---|---|---|---|---|
| 1024×640（最小） | 35 | 192 | 220 | 804 | 413 |
| 1280×800（基准） | 44 | 240 | 256 | 1024 | 516 |
| 1600×900 | 50 | 270 | 300 | 1300 | 580 |
| 1920×1080 | 56 | 300 | 300 | 1620 | 724 |

**用户区域 `UserArea` 两行布局（★#193）**

`UserArea = (0, H-userH, W, userH)`；内边距 `pad=12`，列间距 `gap=10`，内容高 `H_in = userH - 2·pad`（基准 **216**）。

★**#193（2026-11-16 用户定稿，对标三国杀官方布局）**：用户区分**两行**——行1 `toolRow`（顶行，`sgs.actionCol`）+ 行2 三列（装备栏 | 手牌区 | 本人武将框）。

```
行1 ┌───────────────────────────────────────────────────────────────────┐
    │ [托管] │ 出牌阶段（条件）│ 等待 X 号位操作 / 房号 N             │ toolRow
    └───────────────────────────────────────────────────────────────────┘
行2 ┌──────────┬───────────────────────────────┬────────────┐
    │ 装备栏    │ 手牌区（弹性，选中上浮）        │ 本人武将框  │
    │ EquipRail│ HandArea                      │ MyHeroFrame│
    │ 5 行文字  │  右上角：手牌 N/M · 范围 N     │ 势力/名/血/│
    │          │         需弃 M 张              │ 身份/勾玉  │
    └──────────┴───────────────────────────────┴────────────┘
```

| 区 | 公式 | 基准值（1280×800） |
|---|---|---|
| `toolRow`（行1，objectName `sgs.actionCol`） | `x=pad, y=pad, w=equipW+gap+handW, h=toolH`；`toolH = clamp(round(0.075·userH), 22, 28)` | **844 × 22** |
| `EquipRail`（行2 最左） | `x=pad, y=pad+toolH+gap, w=clamp(round(0.16·W), 170, 230), h=H_in−toolH−gap` | **205 × 184** |
| `HandArea`（行2 中间） | `x=pad+equipW+gap, y=pad+toolH+gap, w=W−2·pad−equipW−heroW−2·gap, h=H_in−toolH−gap` | **629 × 184** |
| `MyHeroFrame`（行2 最右） | `x=W−pad−heroW, y=pad+toolH+gap, w=H_in·r_h, h=H_in−toolH+gap` | **162 × 184** |

> ★#193 与旧版差异：① 托管小按钮（`dp(64)`）+ 阶段提示（`showPrompt` 条件显示）+ 状态小字合并为**行1 toolRow**，装备栏上方靠左；② 本人武将框移**最右**（原 ActionCol 位置）；③ 原 ActionCol 独立列取消，手牌区吃掉其宽度；④ **手牌计数（手牌 N/M · 范围 N · 需弃 M 张）在手牌区右上角**（原 MyHeroFrame 行2/行3 迁来）；⑤ 「设置」快捷按钮删除（与 MenuBar 重复入口）。★`PromptStrip` 只占 `HandArea` 列的顶部子区（8.2.2 / 8.4.1 / 8.5.1 / 8.8.1 按本节口径适配）。

**`PromptStrip`（★十周年官方最新方式：提示文字在手牌区上方、按钮按需出现）**

`PromptStrip` 是 `HandArea` 列的**顶部子区**，`(x2, pad, handW, promptH)`；`promptH = clamp(round(0.32·userH), 70, 96)`（基准 **77**）。行2 三列宽度公式、`EquipRail` / `MyHeroFrame` 几何**零改动**，仅 `HandArea` 内部纵向切两段。

| 段 | 位置（相对 `HandArea` 列） | 尺寸 | 内容 / 显隐 |
|---|---|---|---|
| `PromptStrip`（上） | `(0, 0, handW, promptH)` | 基准 **629 × 77** | **仅本人回合 / 本人 `currentAsk` 时显**；其余时刻不创建任何控件（不是隐藏、不是禁用），`PlayStrip` 用满 `H_in` |
| ① 文字行 | `(0, 0, handW, 0.38·promptH)` | 基准 29 | 左：`PhaseTag` **彩色阶段标签**（位于**装备栏与手牌区交接处偏右**，`x = clamp(round(0.02·handW), 4, 16)`，即紧邻 `HandArea` 左缘）；紧挨其右：`JudgeChips` 判定图标；其余宽度为 `PromptText` 书法大字「**出牌阶段：请选择一张牌**」（阶段名取 `phaseId` 中文，操作引导取 `i18n.js::promptMap[currentAsk.prompt]`，**禁止裸英文 key**，未命中回落「请按提示操作」） |
| ② 倒计时条 `CountdownBar` | `(0, 0.38·promptH, handW, 6)` | 6dp | **紧贴文字行下方**；`currentAsk.timeout_ms`（G-01）单调钟递减；<25% 转朱砂；超时后面板禁用并清条（8.7）。★与中央区 `PlayTimerBar`、Ask 浮层同源，不重复起 Timer |
| ③ 按钮行 `ActionButtonRow` | `(0, 0.38·promptH+6+gap, handW, 0.42·promptH)` | 基准 32 | **按需出现子集**（★**非常住**）：依 `currentAsk.type` 与 9.3 数量校验决定显「确定 / 取消 / 结束出牌」中的哪几枚，**不用的按钮不创建**；可能只有「确定 + 取消」，也可能三枚齐全；水平居中于 `handW`（8.8.2 显隐表） |
| `PlayStrip`（下，手牌区） | `(0, promptH+gap, handW, playH)` | `playH = H_in − promptH − gap`（基准 **129**）；未显 `PromptStrip` 时 `playH = H_in` | 手牌卡按 8.5.1 渲染，卡高改由 `playH` 派生；右缘内嵌 `SkillRail` |

★**阶段色（全部走 `SgsTheme.color.phase.*`，`resources/theme/<name>.json` 唯一来源）**：准备=暗金、判定=靛青、摸牌=墨绿、出牌=朱砂、弃牌=琥珀、结束=灰金；`SKIPPED` 用 `semantic.disabled`。`PhaseTag` 底色与 `PromptText` 的阶段名前缀用同一令牌，换肤时只改一个 JSON（3.8.7）。
★**`JudgeChips`（乐 / 兵 / 电等判定图标）位于 `PhaseTag` 右侧**，最多 3 枚自绘中文首字 chips（零位图，3.6）；`EquipRail` 顶部**不再放判定区**（8.4.1）。
★**`SkillRail`（本人技能按钮）位于 `PlayStrip` 右缘内嵌竖列，从右下角起往上逐枚堆叠**：`skill_i` 的 `y = playH − (i+1)·(chipH+4)`，`x = handW − chipW − 4`，每枚 56×22 `radius.pill` 金框暗棕胶囊 + 技能中文名 + 类型角标，最多 5 枚 +「⋯」展开；数据 `heroSkills(heroId)` / `grantedSkills`（8.10）。**不再放在 `MyHeroFrame` 内**（8.2.2）。

**菜单栏 `MenuBar`**

```
┌──────────────────────────────────────────────────────────────────────┐
│ ◀ 公告滚动横幅（左，弹性占宽）                    [设置] [皮肤] [返回] │  h = menuH
└──────────────────────────────────────────────────────────────────────┘
   ↑ pad=12          ↑ 横幅右界 = 0.62·W       ↑ 右按钮组右对齐，右界 = W-12
```

| 子区 | 位置 | 尺寸 | 内容 / 数据源 | 交互 |
|---|---|---|---|---|
| 公告横幅 `MarqueeBar` | `(12, 6, 0.62·W - 12, menuH - 12)` | 基准 **782 × 32** | `gameClient.bannerText`（**只认 0x1023 服务端定时推送**，含 `repeat/speed` 覆盖值）；`announcementChanged(revision, enabledCount)` 只驱动公告页角标（5.4），**不驱动横幅** | 每轮从**右缘外进入**，以 `SgsTheme.anim.marqueeSpeed`（默认 90dp/s，可被服务端 `speed_px_s` 覆盖）匀速左移出左缘；**满 `bannerRepeat`（默认 3，可被服务端 `repeat` 覆盖）轮后整条收起**（`visible=false`、高度归零，版面回到无横幅状态）；`duration_ms` 到点强制清除；hover 暂停；点击展开公告全文浮层；**无推送（`text` 为空）不显示、不占位、不显示兜底文案** |
| 右按钮组 | 右对齐，右界 `W-12`，垂直居中 | 每枚 **32 × 32** `GiltIconButton`（`SgsTheme.size("iconBtn")`），间距 `gapMd` | 从左至右：`设置`、`皮肤`、`返回`（纯图标，hover 出中文提示） | 见下 |
| 设置 | — | 32×32 `GiltIconButton{iconId:"settings"}` | 打开 `SettingsPage`（11.3） | 不中断对局 |
| 皮肤 | — | 32×32 `GiltIconButton{iconId:"skin"}` | **A-01 降级口径**：Toast 提示 + 打开 `SettingsPage`「主题」分组，由 `SgsTheme.loadTheme()` 即时换肤（`themeRevision` + `Image.cache:false`）；外部图片目录仍由 `SGS_ART_DIR` 启动期读取。★不弹独立「皮肤选择」模态，不做假入口 | 见 A.6 登记项 A-01；**D4-11（2026-11-15 修订）**：原文写「打开皮肤选择（内嵌资源 / `SGS_ART_DIR` 外部目录）」，与 14 章「A-01 已关闭」及 `GamePage.qml:450-457` 实现不符，属过时表述，改方案书 |
| 返回 | — | 32×32 `GiltIconButton{iconId:"back"}`，线性 chevron；hover 提示「退出对局」 | 二次确认后退出对局（危险语义由确认框承担，不再把按钮本身涂成危险色） | 见下 |

**★返回 = 强制退出对局 = 逃跑（源码语义）**

- 依据总体方案书 8.10：`LeaveRoom` 本身不校验房间状态，但存活玩家在 PLAYING 期发 `LeaveRoom` 会被插件 `onBeforePlayerLeaveRoom` 拦截，插件**直接按 `fled=true` 立即判逃跑**（扣分、不等待断线宽限），座位保留到本局结束。
- UI 必须弹**模态二次确认**，文案按 `selfSeatInfo.alive` 分支：
  - 存活：「退出对局将被判定为**逃跑**并扣分，且本局无法再加入。是否继续？」→ 确认：普通场 `leaveRoom()` / PVE `leavePveSession()`。
  - 已阵亡（`alive=false`）：「离开本局（阵亡离场，不判逃跑）」→ 确认同样调 `leaveRoom()`，服务端放行。
- **禁止**把"返回"做成直接 `StackView.pop()` 的纯界面回退；必须走 `GameClient` 调用链。
- 对局中禁止改密（2.2）、禁止把返回按钮藏进多级菜单。


**层级（z-order）与遮罩**

| z | 层 | 归属 | 说明 |
|---|---|---|---|
| 0 | 桌面背景 | `SgsTheme` 渐变自绘 | 无位图（3.6） |
| 10 | 四区常驻控件 | 各区 | 座位、手牌、聊天框、菜单栏 |
| 20 | `EventFxLayer` | 中央区 | `enabled:false`，不吃鼠标（3.8.3） |
| 25 | `HeroDetailCard` / `PlayerInfoCard` | 全局根部 | hover / 单击资料浮层；仅在触发时出现，浮层内部 `Flickable` 吃滚动，不拦截其它座位的 hover 切换（8.2.5 / 4.5.4） |
| 30 | Ask 浮层 + 倒计时 | 中央区 | **临时层**，仅 `currentAsk` 非空时出现；压暗遮罩只覆盖中央区，不覆盖用户区/聊天区 |
| 40 | Toast / 横幅 | 全局 | 挂 `main.qml` 根部 |
| 50 | 模态对话框 | 全局 | 返回确认、设置、皮肤、升级、昵称 |

**红线**

1. **QML 内禁止出现区域尺寸的 px 字面量**，一律 `SgsTheme.size(name)` / `SgsTheme.dp(x)` / 本节四区几何公式（V3-3 静态检查扩展到几何字面量）。
2. **中央表演区 `stage` 不得被任何常驻面板覆盖**（3.8.4）；Ask 浮层是唯一允许临时遮挡的层，且必须可关闭/自动消失。
3. **用户区域高度恒定**，不随手牌张数、Ask 面板、聊天展开而变化；手牌区高度恒定（本节四区几何公式）。
4. 座位数量变化（3→8 人、断线占位）**不得引起布局跳动**：所有槽位固定、空位渲染占位框（4.5.4 同纪律）。
5. 四区比例与 `s` 是**两个独立量**：改窗口大小不重算字号以外的控件内部结构，改字号不重排区域。


**要点速查**

| 要点 | 约束 |
|---|---|
| **四区** | 菜单栏 / 中央区域 / 聊天区域 / 用户区域；比例按视口计算，禁止写死（本节四区几何公式） |
| **中央表演区 `stage`** | ★不得被任何常驻面板覆盖；座位尺寸求解把它当**禁入矩形**（8.1.1 / 8.1.3） |
| 座位环 | 按 `seat_count` 3–8 人用官方十周年分区公式 + 尺寸求解算法（8.1.2–8.1.4）；**绝不排成一行**；1v1 / 欢乐成双由 8.1.2 的官方分区回退算法承担 |
| Ask 面板 | 永远置顶、居中偏下，带背景压暗遮罩（仅覆盖中央区）；倒计时条附在面板上；非本人 Ask 不显示倒计时 |
| 手牌区 | 高度恒定（不随张数变化），先重叠压缩后横向滚动 + 两端渐隐；选中态上浮 12dp（8.5.1） |
| 本人信息 | 武将框内势力 / 位次汉字 / 武将名 / 勾玉血槽 / 身份全部锚定叠层（8.2.2）；手牌计数在手牌区右上角（#193，4.5.5） |
| 聊天 / 战报 | **右侧常驻两框**（出牌记录 + 聊天 tab），见 5.5 |
| 托管 | 用户区域 toolRow 左端（装备栏上方）小按钮 `requestToggleTrustee()`（`dp(64)` 宽）；与本地 AutoPlay 是两条路径（8.8.1） |
| 返回 | 菜单栏最右「返回」= 强制退出对局 = 逃跑，必须二次确认（总体方案书 8.10） |

#### 4.5.6 `ResultPage` 结算页

- 中部：胜利阵营标题（主忠/反贼/内奸/平局）+ 逐座位卡片（昵称 + **身份中文名**（此时全部亮明）+ 是否逃跑 + 积分增减）；**自己那一行高亮**。
- 底部按钮按模式二分支（**不可复用**）：普通场/竞技场 → "返回房间并准备"；PVE → "再来一局" + "返回大厅"（**无"返回房间"**）。★#191（2026-11-16）：「返回大厅」= 回大厅「人机对战」页签（**保留 `selectedModeId`**，同 7.1.3 取消匹配口径，不得走 `resetLocalState()` 把用户踢回首页）；离场经 `leavePveSession()`，**先离会、收 `pveSessionEnded()` 后再路由**（pending 链）——立即清 `resultVisible` 会与 `inRoom_` 残留竞态闪现 PVE 不存在的房间等待页。「再来一局」在旧会话未回收（settle 窗口内）时同样先离会再重建，否则被服务端 10022 拒。
- ★积分一律从 `results[]` 中自己那一行取，不用 `score_delta_myself` 兼容字段。

#### 4.5.7 `ReplayPage` 回放页

> ★**2026-11-13 用户评审修正**：旧实现点「录像」**直接**进 `GamePage`（回放页），没有选择录像这一步——不符合行业标准。正确链路是 **「录像列表 → 选中一条 → 进回放页播放」**。

| 环节 | 实现 | 约束 |
|---|---|---|
| ① 录像入口 | 首页右侧功能列「对局录像」/ 设置页「录像」tab 的「打开录像列表」→ `AppUi.openDialog("ReplaySelect", {})` | 不作为「点了没反应」的假入口；列表为空时给引导文案（提示开自动录制 / 把 `*.sgsr` 放进目录） |
| ② 录像列表 `ReplaySelectDialog` | 只读表格：模式 / 文件名 / 修改时间 / 大小 + 每行「播放」按钮；顶部「刷新」+ 目录小字；底部「关闭」 | 目录由 **`SgsReplayCatalog`（C++ 只读扫描）** 提供，**QML 不碰 QDir / 文件系统**；目录取 `GameClient::recordDir()`（运行时 `replays/`） |
| ③ 进回放页 | 选中行 → 写 `AppUi.selectedReplay` → `openSubPage(Route.PAGES.replay)` | 回放页**只显示选中的文件名**，不自己扫目录；「返回」清 `selectedReplay` |
| ④ 回放本体 | 复用 `GamePage` 的**全部组件**（座位环 / 手牌区 / 中央表演区），顶部替换为**回放控制条**（播放 / 暂停 / 单步 / 倍速 / 进度条 / 帧号（事件序号）） | ★回放**不显示** Ask 面板（无应答方），只播放事件表现与状态变更 |
| ⑤ 帧解码 | **不在第 1~7 章**：逐帧解码 / 倍速推进 / 事件重放归 12.1 | 数据源未就绪时控制条按钮统一 `disabled`，**不给"点了没反应"的假入口**；第 12 章已落地真实数据源（`replaySourceReady = gameClient.replayActive`），该禁用态仅作为打开失败 / 空录像时的兜底 |

#### 4.5.8 选将对话框 `HeroPickDialog`（★压在 `GamePage` 上的模态浮层；普通场 / PVE 完全同一套）

**流程定位（2026-11-24 官方流程）**：匹配完成后**直接进入对局页面**（按座位号就座、主公身份亮出）→ 主公选将 → 其余玩家同时选将 → 全员选完同时亮出武将 → 正式开战。选将不再独立成页，而是 `GamePage` 内的模态对话框；`HeroPickPage` 仅保留为旧服务端（`GameStartPush` 晚于 Ask）的兜底宿主。

| 区域 | 内容 | 数据源 |
|---|---|---|
| 宿主 | `GamePage.heroPickLayer`（z=45）：`currentAsk.type===17` 时**不压暗桌面**，直接把 `HeroPickDialog` 浮在真实对局桌面上；无本人 Ask 且 `!heroPickDone` 时显示等待浮层（同样不遮桌面，座位与主公身份全程可见） | `currentAsk` / `heroPickDone` |
| **非主公（左右两列）** | 左列（窄）：顶部「**主公已选择**」→ 主公武将图（`image://sgs/hero/<lord_hero_id>` + 剪影兜底）→ 下一行「**您的身份是<身份名>**」；右列：候选卡横排 → 底部 `CountdownBar` + 剩余秒 + 「确定」 | `self_role`(14) / `lord_hero_id`(16) / `hero_candidates`(13) / `timeout_ms` |
| **主公（单列）** | 顶部「**您的身份是主公**」→ 候选卡横排 → 底部倒计时 + 「确定」；不再分左右两列 | `hero_pick_phase=1`（`lord_hero_id` 为空） |
| 等待态 | 本人暂无 Ask：「主公正在选将…」/ 本人已选（`AppUi.heroPickSubmitted`）：「等待其他玩家选将…」 | `selfSeatInfo.role` / `AppUi.heroPickSubmitted` |
| 候选武将区 | `HeroPickPanel`：武将图/占位 + 中文名 + 势力徽 + 勾玉上限 + 技能摘要；单击选中、双击确认、hover 展开全文 | `hero_candidates` 下标语义（9.3） |
| 收口 | 全员选完 → `GameStart` 事件 → `GameClient.heroPickDone=true` → 选将/等待浮层同时消失，`GamePage` 的身份文字提示此时才弹 | `heroPickDoneChanged` |

**★强制约束**

1. **匹配完成即进入对局页**：`route.js` 中 `inGame` 优先于 `heroPicking`；正常链路不得再出现「整页选将 → 再进对局」。
2. **服务端时序**：主公先选（`hero_pick_lord_first_`）；主公应答后其余座位同时下发 Ask（`hero_pick_all_open_`）；全员完成后才发牌并触发 `GameStart`。非主公 Ask 必须携带主公已选武将（`lord_hero_id`）。
3. **身份提示在对话框内**：非主公左列、主公顶部直接显示「您的身份是…」；`GamePage` 的开局身份文字提示门控到 `heroPickDone`，避免重复与顺序错误。
4. **倒计时**：`currentAsk.timeout_ms` 驱动（G-01 单调钟），超时走 G-03 系统代答；确认走 `answerAsk({ indices: [下标] })`。
5. **候选下标语义不变**：`hero_candidates` 下标即应答值，禁止按武将名匹配。
6. **AI 座位**由服务端 `tick_hero_pick()` 自动选将；UI 只呈现主公已选与等待态，不给 AI 画可点控件或倒计时。
7. **不新增消息号、不递增协议 MINOR**：仅 `AskPush` 追加字段号 14–17；`heroPickDone` 为客户端本地只读属性（双端契约同步）。
8. **不压暗桌面**：选将/等待浮层下方必须是对局页面本体（座位、主公身份、桌面可见）。禁止用 `overlayDark` 整屏遮罩制造「黑底弹窗」。
9. **匹配过程必须可见**：`Route` 中 `matching` 压过 `inGame`；`MatchPage` 按 `aiJoinStepMs=300ms` 逐个点亮 AI 座位并显示 `(已加入/总数)`，最短展示 `max(主题下限, aiCount×300ms + anim.turn)` 后才退出到对局页。服务端 `GameStartPush` 提前到选将前**不得**导致匹配动画一闪而过。
10. **AI 节奏拟人化**：服务端有真人在场时，AI 每次出牌/响应间隔 1–3s 随机；选将阶段 2–3s 随机（按座位独立计时），保证客户端能看到「主公正在选将…」再进入本人选将。

**样式**：`GiltFrame` 回纹金框 + 牌匾书法标题（主公「主公选将」/ 非主公「选择武将」）+ 武将卡 `bg.panel` + 势力色细条 + 金/朱砂 `GiltButton`；身份文字用 `role.*` 身份色；全部走 3.8.6 矩阵与 3.8.8 自绘构件，零位图。

### 4.6 验收步骤

| 编号 | 验收项 | 方法 | 通过判据 | 自动/人工 |
|---|---|---|---|---|
| V4-1 | Mock 模式可独立运行 | 见本节 | 按总体方案书 **2.6.1 阶段五** 的 Mock 变体命令完成配置与编译（命令与标准路径不在本文重述），`QT_QPA_PLATFORM=minimal ./sgs_qt` 启动成功，无 QML 报错；正式 Release 产物不带 `SGS_QT_USE_MOCK`、不含 `MockGameClient`，安装与运行时布局符合 2.6.5 | 自动+人工 |
| V4-2 | 全界面可独立点击 | 见本节 | Mock 模式下 8 人假座位、假手牌、每 3 秒假事件、预编排假 Ask 序列（含 USE_CARD/RESPOND_SHAN/RESPOND_TAO_OTHER/HERO_PICK）全部可渲染、可交互 | 自动+人工 |
| V4-3 | QML 零 `#ifdef` | 见本节 | QML 目录内检索 `SGS_QT_USE_MOCK` / `Mock` 字样，命中 0 | 自动+人工 |
| V4-4 | 契约一致性（自动化） | 见本节 | 第 14 章脚本比对 `GameClient` 与 `MockGameClient` 的属性/信号/`Q_INVOKABLE` 集合，差异为 0 | 自动+人工 |
| V4-5 | 路由正确 | 见本节 | 依次触发 connected→loggedIn→inRoom→inGame→gameOver，页面按 4.3 状态表正确切换；PVE 走 `sessionId` 分支不卡在房间页 | 自动+人工 |
| V4-6 | 异步顺序 | 见本节 | 登录后立即建房会被服务端拒绝的场景不出现（即不存在"connect 后同步 login"的写法）；人工审查 QML 确认 | 自动+人工 |
| V4-7 | 既有静态检查不回归 | 见本节 | `S9-G01/G02/G03/G04` 仍通过（`qml/main.qml` 路径保留、`option(SGS_BUILD_QT_GUI` 分段 find、qrc 前缀齐全、**`sgs_core` 以相对 `add_subdirectory(sgs_core)` 引入**）；★不设 `SGS_CORE_DIR` 之类的可覆盖变量——2.6.3 要求客户端是独立工程，改成变量形式会让本地 `sgs_core` 副本被外部路径顶掉（D4-10 / 2026-11-15 修订） | 自动+人工 |
| V4-8 | 页面布局齐备（4.5） | 见本节 | 逐页核对：`ServerSelectPage` / `LoginPage` / `RegisterPage` / `ModeSelectPage` / `ModeLobbyPage` / **`HeroPickPage`** / `RoomPage` / `GamePage` / `ResultPage` / `ReplayPage` / `RankPage` / `AnnouncePage` / `SettingsPage` / `ProfilePage` / **`MatchPage`** **十五个页面**的区域划分与 4.5 一致；无页面缺区域 | 自动+人工 |
| V4-9 | 中央表演区不被遮挡 | 见本节 | 8 人满员 + 手牌 20 张 + Ask 面板弹出三种叠加态下，中央表演区仍可见且不被常驻面板覆盖；四区几何与 4.5.5 一致 | 自动+人工 |
| V4-10 | 多分辨率自适应 | 见本节 | 1024×640 / 1280×800 / 1600×900 / 1920×1080 四档窗口尺寸下，无文字截断、无控件重叠、无内容溢出；四区几何按 4.5.5 公式、控件尺寸走 `SgsTheme.dp()`（人工审查确认无写死 px） | 自动+人工 |
| V4-11 | 首页 / 模式大厅不做无谓轮询 | 见本节 | 抓包确认停留在 `ModeSelectPage` / `ModeLobbyPage` 期间**不产生周期性请求**（模式列表进首页拉一次、房间列表进模式大厅拉一次，公告/排行仅在进入或手动刷新时拉取） | 自动+人工 |
| V4-12 | 无昵称强制流程 | 见本节 | 清空昵称后登录进首页，个人中心显示「未设置昵称」红点并强制引导 `NicknameDialog`，未完成前建房/入房/匹配入口禁用；五类失败码（10003/10004/10005/10006/10007）均给出正确中文提示 | 自动+人工 |
| V4-13 | 竞技场占位画面 | 见本节 | 模式列表返回 `identity_arena` 时随大厅「竞技场」页签渲染 `ArenaSoonPanel` 占位（国风牌匾 + 书法大字 + 中文说明，与 `MatchPage` `comingSoon` 同源）；**抓包零 `0x1082`**、不排队计时、不进入匹配流程；入口仍由 `0x1040` 驱动（禁止硬编码隐藏） | 自动+人工 |
| V4-14 | 四区几何 | 四档窗口（1024×640 / 1280×800 / 1600×900 / 1920×1080）测量四区边界 | 与 4.5.5 公式一致（±1dp）；用户区域恒为整行、聊天区恒在右、中央区拿到全部剩余宽度 | 自动 |
| V4-15 | 菜单栏与返回 | 点返回 / 皮肤 / 设置，构造存活与阵亡两态 | 存活弹「判定为逃跑」确认并走 `leaveRoom()`；阵亡弹「不判逃跑」；皮肤/设置不中断对局；横幅随 `announcementChanged` 刷新 | 人工 |
| V4-16 | **流程顺序（有意偏离①）** | 从启动到开局完整跑一遍，抓包核对调用时序 | `connectToServer()` → `connectedChanged(true)` → `login()`/`registerAccount()` → `loggedInChanged(true)` → `ModeSelectPage` → `ModeLobbyPage`；未建连时登录/注册按钮不可用；切换服务器必断开回选择页 | 自动+人工 |
| V4-17 | 注册页能力边界 | 逐项核对 `RegisterPage` 字段与调用 | 仅账号/密码/确认密码/昵称（可选）；`registerAccount()`/`loginOrRegister()` 作用于当前服务器；无手机号/验证码/实名/第三方/找回密码控件；四类昵称失败码逐条可读 | 自动+人工 |
| V4-18 | **官方两级页面** | 登录后点身份局大按钮、返回、再进人机页签 | 首页只显大类大按钮与个人中心，点大按钮才进 `ModeLobbyPage` 显示三页签与房间列表浮层；返回回首页且**不退出登录、不断开连接**；房间列表浮层居中且不被常驻面板压住 | 自动+人工 |
| V4-19 | 非对局页自适应 | 四档窗口逐页测量面板/大类大按钮/房间浮层 | 按 4.5 几何公式重排；无写死 420/240/300；窄屏功能收进「更多」；无截断、无重叠 | 自动+人工 |
| V4-20 | 官方国风构件 | 逐页核对 3.8.8 九构件 | 牌匾/回纹金框/角花/印章/书法字/金朱砂按钮/在线绿点/选中金描边/水墨底全部自绘且呈现；主操作无绿色按钮 | 人工 |
| V4-21 | **选将期路由与匹配表演（官方流程）** | 人机对战创建会话 + 普通场建房开局各一次，录屏记录页面切换序列与节奏 | 匹配页完整演完「AI 逐个加入（300ms/位，含 `N/总数` 进度）」后才进入 `GamePage`（不得因提前的 `GameStartPush` 一闪而过）；进入后先见「主公正在选将…」（AI 主公思考 2–3s），再弹本人选将浮层；浮层下方是真实对局桌面（**非黑底**）；**不得**先出现整页 `HeroPickPage`；`heroPicking` 由 `currentAsk.type=17` 置位、由 `heroPickDone` 清位；无新增消息号 | 自动+人工 |
| V4-22 | **选将兜底页身份占位与候选卡**（仅旧服务端） | 强制 `inGame=false` + `AskPush(type=17)` 取兜底画面 | `HeroPickPage` 仍可渲染「身份分配中…」占位与候选卡，`answerAsk({indices:[下标]})` 回传下标 == 服务端选中武将；页面不被正常链路触发 | 自动+人工 |
| V4-23 | 普通场 / PVE 选将等价 | 两种模式同一套对话框逐项比对 | **同一 `HeroPickDialog` 组件**：非主公左右两列、主公单列；身份提示 / 主公已选 / 候选卡 / 倒计时四要素齐全；普通场与 PVE 无结构差异 | 人工 |
| V4-24 | 选将期降级 | Mock 只发 `AskPush(type=17)` 且 `GameStartPush` 字段缺失 | 对话框仍可渲染：`self_role` 缺省 255 时按「身份未知」显示，`lord_hero_id` 为空时显示「主公正在选将…」；无白屏、无 `players` 取值异常 | 自动+人工 |
| V4-25 | **服务器列表增改删（UI）· 唯一例外** | 添加 / 编辑 / 删除 / 删除 `builtin` 条目 / 重名 / 非法 host / 越界端口，并在操作前后逐字节比对源码与安装根 JSON | UI 以 `QSaveFile` 原子写**用户态** `servers.json`（`AppConfigLocation` / `SGS_CONFIG_DIR`，UTF-8、保留未知字段）；**源码树 `resources/config/servers.json` 与安装根 `config/servers.json` 逐字节不变**（出厂 1 条默认服务器恒定）；列表立即刷新、重启与重新安装后仍在；非法输入逐项红字提示且不落盘；`builtin` 删除被拒 | 自动+人工 |
| V4-26 | **改 JSON 的两条合法路径** | ① 改源码树 `resources/config/servers.json` 后按总体方案书 2.6.1 重新安装；② 改用户态 `servers.json` 后点「重新读取配置」；并验证直接编辑安装根 `config/servers.json` 会被下次安装覆盖 | ① 安装根只读出厂副本随安装更新、生效，源码出厂文件本身只由发布者改；② 列表按新内容刷新，不重启，**不写回源码目录**；`lastUsed/reachable` 等程序字段不被覆盖丢失；安装目录内文件被确认为只读部署产物、不作为编辑入口 | 自动+人工 |
| V4-27 | **点服务器名即连接** | 分别用 IPv4 与域名条目单击服务器显示名 | 直接发起 `connectToServer()`，无需二次确认；参数与 JSON 一一对应；`connectedChanged(true)` 后进 `LoginPage`；失败保持选择页并写回 `reachable=false` | 自动+人工 |
| V4-28 | 首页 / 大厅能力对齐 | 按 6.1.2 表与 6.1.0 场次级白名单逐项核对 15 个页面的入口（含 `MatchPage` 两态与 `PveSetupDialog`） | 无服务端已实现能力缺 UI 入口；无「有能力却点不动」的假按钮 | 人工 |
| V4-29 | **构建 / 安装目录约定** | 静态检查全部 `CMakeLists.txt` + 按总体方案书 2.6.1 阶段五实跑一次 | `CMakeLists.txt` 内零任何具体构建 / 安装目录或绝对路径字面量；`install()` 全用相对 `DESTINATION`；安装后符合总体方案书 **2.6.5**：安装时落盘 `bin/` / `config/`（含 `servers.json` 与 `mode_ui.json` 两个只读副本）/ `share/sanguosha/`（五个规则 JSON 与主题、位图、音频、字体，均为只读部署副本、程序不写入、禁止直接编辑），运行时生成 `logs/` / `replays/` 与用户态 `servers.json`；安装根即运行时根、无独立 `runtime/` 子层；全链路 `Release`；换 `-B` / `--prefix` 不改任何 CMake 即可重建 | 自动+人工 |

#### 4.6.1 2026-11-15 全面复审修订说明（代码与方案书同步）

> 本表逐条登记「方案书 ↔ 代码」差异的处置结论。**判据来源**：`S10_ch4_测试与验收.md` 的 L1 / L2 门禁、24 项手动取证截图、Release + Mock 双构建零告警记录。改动只留工作区，未提交版本库。

| # | 差异 | 处置 | 理由 |
|---|---|---|---|
| D4-1 | `HeroPickPage.qml` 用 `AppUi.matchKind === "pve"` 判 PVE，而 `matchKind` 默认就是 `"pve"`、普通场从不改写 → 普通场选将页显示「AI · N 号位」且隐藏「身份分配中…」 | **改代码** | 用户可见的正式环境缺陷（4.5.8 强制约束 5 / V4-22）。改取服务端权威源 `gameClient.sessionId > 0`，与 `GamePage.confirmExit()` 同口径；身份占位改为恒显，PVE 座位条用双端 `verticalCenterOffset` + `chipH` 上限分层 |
| D4-2 | 修复 D4-1 后，原本被 PVE 分支遮住的**普通场座位胶囊**才可见：`caption*6.4` 固定宽单行塞「N 号位 · 选将中」，8 人时文字溢出、互相压叠，还压住身份占位第二行 | **改代码** | 真缺陷，当场修（6 节缺陷纪律）。改宽度自适应 + 两行文本 + 显式 `width`/`elide`，右界让开自绘牌背，身份占位统一上移 |
| D4-3 | `apps/sgs_qt/CMakeLists.txt` 缺 `resources/fonts/` 的 install 规则，安装根没有 `share/sanguosha/fonts/` | **改代码** | 2.6.5 允许字体**内容**可整体缺失，但 install 规则不可缺，否则用户放入 `*.ttf` 后重装也不分发。补 `OPTIONAL` + `FILES_MATCHING`，并锁死 CMake 要求的顺序（放反会 configure 失败） |
| D4-4 | V4-15「阵亡离场，不判逃跑」分支在 Mock 里无法构造（`alive` 恒 true），验收文档登记为「待 GUI 补」 | **改代码（只读取证开关）** | 新增 Mock 私有环境变量 `SGS_MOCK_DEAD=1` 与诊断开关 `--exit-confirm`，走真实 `GamePage.confirmExit()` 弹模态、`onOk` 不触发，不发 `leaveRoom`/`leavePveSession`。不新增任何公共 API（V2-17a / V4-4d） |
| D4-5 | `check_s10_ch4.py` 多条判据读含注释全文、断言过松：`V4-7d` 被 `CMakeLists` 注释里的 `SGS_CORE_DIR` 喂绿、`V4-26b` 被注释里的 `resources/config` 喂绿、`V4-21e` 被注释里的 `heroPicking` 喂绿、空 glob 恒真、`--dump-route` 绕过 `main.qml` 的 `Loader.source` | **改判据** | 门禁假绿。全量改用去注释文本（含 CMake 专用 `#` 注释剥离）、真实接线正则、集合基数下限与反向断言；新增 V4-5e / V4-6 / V4-8f / V4-13e / V4-15 / V4-22a…e / V4-27 / V4-29e 共 15 条，L1 从 44 → **59** |
| D4-6 | 4.1「唯一方式 `setContextProperty`、避免 `qmlRegisterSingletonType`」与 `main.cpp` 实际注册 9 个 QML/C++ 单例不符 | **改方案书** | 口径收窄为「**业务层**唯一」，基础设施（主题/图标/UI 本地态/用户态配置）本就必须跨文件共享。改代码回退会破坏 15 页引用，属功能倒退 |
| D4-7 | 4.2 / 验收文档 0.2「只改 `main.cpp` 一行类型」 | **改方案书 + 改验收文档** | 实际是条件编译块（头文件条件 include + 类型选择）；Mock 变体目录也不是 `build-release/sanguosha_client_mock`，而是 `build-mock/sanguosha_client` + `install-mock/sanguosha_client`（2.6.1 阶段五） |
| D4-8 | 4.3「`ApplicationWindow` + `StackView`/`Loader`」 | **改方案书** | 实际 `Window` + 唯一 `Loader`，无回退栈；4.4 / 验收文档第 1 节本来就写「唯一 Window + 唯一 Loader」，原文是本章内部矛盾 |
| D4-9 | 4.3「`main.qml` 的四个 UI 本地态」 | **改方案书** | 实际由 `qml/state/AppUi.qml` 单例承载 10 项，且 `id` 不能跨文件引用 |
| D4-10 | V4-7「`SGS_CORE_DIR` 变量形式」 | **改方案书 + 改判据** | 2.6.3 要求客户端是独立工程，实际用相对 `add_subdirectory(sgs_core)`；可覆盖变量会让本地副本被外部路径顶掉 |
| D4-11 | 4.5.5 MenuBar「皮肤 → 打开皮肤选择（内嵌资源 / `SGS_ART_DIR`）」 | **改方案书** | 14 章已登记「A-01 关闭：主题包即时生效已落地」；实现是 Toast + 打开设置页「主题」分组（`SgsTheme.loadTheme`），不做假入口 |
| D4-12 | 4.5.8 强制约束 1「不按 `sessionId` 分支」与同节座位条「PVE 的 AI 显 AI·N 号位」、V4-23 自相矛盾 | **改方案书** | 明确「同一页 + 同一套控件/几何，唯一差异只在座位状态条且取 `sessionId>0`」 |
| D4-13 | 4.5.8 底部操作写 `answerAsk({chosen_indices:[下标]})` | **改方案书** | QML 契约键是 `indices`；`chosen_indices` 是 `GameClient::answerAsk()` 内部映射后的**线上字段**，照抄会发空应答触发 10021 |
| D4-14 | V4-22 与 V10-21 重复登记「开局揭晓动画」；验收文档 M-11 把第 10 章未实现内容写成「部分通过」 | **改方案书 + 改验收文档** | 开局揭晓属 10.3.1 / V10-21 的交付物，第 4 章只验选将页骨架；M-11 改标「顺延第 10 章，不冒充通过」 |
| D4-15 | `S10_ch4_测试与验收.md` 第 6 节顺延 #1「`config/mode_ui.json` 未创建」、#3「座位环分区公式待第 8 章」均已失真 | **改验收文档** | 磁盘复核：安装根 `config/mode_ui.json` 与 `config/servers.json` 都在；第 8 章分区公式已落地 |
| D4-16 | 验收文档 9.1 中 M-1/M-4/M-6/M-12/M-13/M-14 仍写「待 GUI 补」，5.1 体积 81.0 MB 过时、L1 44 项过时 | **改验收文档** | 本轮已补跑全部可离线完成的手动项并出 24 份证据；D-04 实测 86.6 MB；L1 终态 **59** |
| D4-17 | `HeroPickPage` 候选卡「中文名 + 势力徽 + 勾玉」横挤一行，卡名被限死 `cardW*0.5`：Mock 下 `liubei` 被 elide 成「liu…」；正式端 `kingdomName`/`maxHp` 必然存在，三件相加超出 115px 金框 | **改代码** | 4.5.8 候选区三件套是本章交付物，属用户可见缺陷。改为「姓名独占一行（显式 `width` + `elide`，不设宽则 elide 永不触发）+ 徽/勾玉第二行」，`hasBadge`/`hasHp` 缺席时第二行整体隐藏；补 L1 `V4-22e` 锁死、截图 `m4_13` 复核 |

---

## 5. 服务器选择、登录 / 注册、账号、公告与聊天（F-01…F-06、F-12、F-47、F-48、F-72、F-74）

### 5.1 服务器选择、连接与登录（F-01、F-02、F-72）

- **配置文件（源码唯一出厂分发源）**：源码树 `resources/config/servers.json`，UTF-8 JSON，**出厂只含 1 条本地默认服务器**（`本地服务器` / `127.0.0.1` / `7777` / `7778` / tcp / `builtin=true`），schema 与字段校验见 1.4；安装后以**只读部署副本**落到安装根 `config/servers.json`。★**唯一例外**：用户后续增改删写用户态文件，**不写回源码目录、不写安装目录**，准确合理（总体方案书 2.6.4 / 2.6.5）。`SgsServerConfig` 单例（QtCore only）负责：启动时按 1.4 的四级顺序读取 → 逐条校验 → 暴露 `servers` 列表模型与 `reload() / upsertServer() / removeServer() / entry() / markUsed() / markReachable() / lastUsedId()` 七个 `Q_INVOKABLE`（★2026-11-14 复审补正：旧文本写 `addServer()/updateServer()` 两个方法，实现把「增 / 改」合并为一个 `upsertServer()`，另补查询与连接结果写回；方法名以 `SgsServerConfig.h` 为准） → 写回用 `QSaveFile` 原子落**用户态** `servers.json`（`AppConfigLocation` / `SGS_CONFIG_DIR`，保留未知字段、2 空格缩进；★**绝不写源码树、绝不写安装根 `config/`**，总体方案书 2.6.5）。★`QSettings` 只存音量等 UI 偏好，**不存服务器条目**；「记住上次服务器」由用户态 `servers.json` 的 `defaultId` / `lastUsed` 承担（2026-11-14 复审补正，见 1.4）。
- **两条维护通道**：① **改出厂基线**（仅群主/发布者）：改**源码树** JSON + 按总体方案书 2.6.1 重新安装（分发级）；② **用户日常增改删**（唯一例外，不写回源码目录）：编辑**用户态** JSON + 界面「重新读取配置」，或 `ServerSelectPage` 的添加 / 编辑 / 删除表单（4.5.1），均写用户态文件。★两者都**不写安装目录**；安装根 `config/servers.json` 恒为只读出厂基线副本（总体方案书 2.6.5）。
- **连接动作**：**单击服务器显示名（整行）→ 按该条目的 `host/port/wsHost/wsPort/transport` 调 `connectToServer()`**；`wsHost` 空回落 `host`，`wsPort=0` 回落 `port`；同时写回 `lastUsed` / `lastServerId`。`host` 支持 **IPv4 或域名**（如 `game.example.com`），UI 不解析、不拼接协议前缀，原样交给 SDK。★心跳间隔与超时不允许 UI 覆盖（12.2 配置一致性红线）。
- **登录 / 注册**：账号 + 密码，`login(user,pwd)`；`RegisterPage` 走 `registerAccount(user,pwd)`。**账号归属当前已连接服务器**，不同服务器之间不互通；填了昵称则登录成功后调 `createNickname()`。
  ★**2026-11-13 变更**：登录页不再暴露「账号不存在时自动注册」复选框（不符合行业标准，用户定稿）；`GameClient::loginOrRegister()` 契约保留供注册链路与既有测试使用，但 UI 无入口。
- **「记住密码」的边界（2026-11-13 新增，★必读）**：登录页「记住密码」由 `SgsLoginPrefs`（QtCore only 单例）持久化，落**用户态** `login.json`（`SGS_CONFIG_DIR` 优先，否则 `AppConfigLocation`），`QSaveFile` 原子写；账号明文、密码做**可逆混淆**（仅避免配置文件明文可见，不提供安全保证）。
  ★**它只回填登录页表单**：不进 SDK 凭据缓存、不调 `setToken` / `login`、**不自动登录**。`logout()` 仍按红线清 `user_`/`pwd_` 并本地吊销 token，因此「记住密码」与「退出登录后不得自动重登」**不冲突**。取消勾选立即删文件；公共 / 共享机器不要勾选。
- **调用链（严格异步，★版本校验先于登录请求）**：

  ```
  [ServerSelectPage] 单击服务器名（servers.json 条目）
      → connectToServer(host, port, wsHost|host, wsPort|port, transport)
      → onConnectedChanged(true) → 进 LoginPage（顶部显示服务器名 + 「版本校验中」）
      → SDK 层 VersionCheck(0x0002) → versionChecked(ok)
          ├─ 不通过 → errorOccurred → 模态升级框 → 阻断，不发 login
          └─ 通过   → 「版本校验通过」→ 登录按钮可用
      → 用户点登录：login(user,pwd)（GameClient 缓存凭据，SDK versionChecked 回调里才真正发 Login 0x0010）
      → modules/game 层 GameVersionBindPush（core/proto 比对）→ versionMismatch → 模态升级框阻断
      → onLoggedInChanged(true) → 进 ModeSelectPage（refreshAnnouncements / getModeInfo）
      → 选中模式 selectedMode → 进 ModeLobbyPage（refreshRoomList）
  ```

  ★源码依据：`game_client.cpp::GameClient` 构造内 `connected` 回调才置 `connected_` 并立即发 `VersionCheck`（12.2 协议层握手红线），`versionChecked` 回调里才 `sdk_->login()`（「版本校验通过后再 login，禁止 connect 后直接 login」）；`GameVersionBindPush` 的 core/proto 不一致发 `versionMismatch`。UI **不自行发版本请求**，只呈现状态与阻断。
- 登录页 / 注册页 / 首页只显示**服务器显示名**；「切换服务器」断开连接回 `ServerSelectPage`；`logout()` 回 `LoginPage`。★**服务端收到 0x0004 后按 `kLogout` 主动关闭连接**（`account_engine.cpp::AccountEngine::logout` 先吊销 token 再 `session->close`），SDK 会在 1s 后自动重连——这不是「保留当前连接」。客户端必须在 `logout()` 里清 `user_`/`pwd_`、复位自动注册标志、本地吊销 token，并把这次断连标记为「预期断连」（不翻 `connected` 态），否则重连后的 `versionChecked` 会拿缓存凭据自动重登，路由出现「服务器选择页 → 登录页 → 首页」三段跳（2026-11-12 实测缺陷）。看门狗 6s 未重连成功才如实回 `ServerSelectPage`。

### 5.2 错误与版本提示（F-03、F-04）

- `errorOccurred(code, msg)` → 全局 `Toast`。
- **★两层版本校验（点击服务器名建连后即开始，登录页呈现）**：

  | 层 | 来源 | 客户端信号 | UI 呈现 |
  |---|---|---|---|
  | L1 客户端版本门禁 | SDK `VersionCheck(0x0002)` / `client_version` | `versionChecked(false)` → `errorOccurred(code,msg)` | 登录页状态条「版本不匹配」+ 模态升级框，**登录按钮禁用、阻断重连** |
  | L2 核心 / 协议版本绑定 | `GameVersionBindPush`（`sgs_core_version` / `sgs_protocol_version`） | `versionMismatch(coreVer, protoVer, clientVerMin)` | 模态升级对话框，列出三个版本号与最低客户端版本，**阻断重连**（不提供"仍要继续"） |

  12.6 第 4 条：SDK 层管 `client_version`，`modules/game` 层管 core/proto，**UI 不做任何版本判断**，只负责呈现状态条与阻断。两层的共同约束：校验未完成时登录按钮禁用；`versionChecked` 通过前 `GameClient` 不会发出 Login 请求（源码 556-562 已保证），UI 无需自己串顺序。
- 错误码呈现：业务错误码 10001–10030 按总体方案书 2.4.2 给出**中文可读文案**（不显示裸码即可，但调试模式可附加码值）。

### 5.3 昵称与资料（F-05、F-06）

- **首次创建昵称**：注册页填了昵称则由注册链路直接 `createNickname()`；老账号 / 自动注册路径无昵称时，进 `ModeSelectPage` 后由**个人中心红点**强制引导 `NicknameDialog`（`createNickname()`），未完成前不开放建房 / 入房 / 匹配。
- **入口分工（2026-11-13 评审结论 + 第二轮定稿）**：**修改昵称在「玩家资料」页**（`ProfilePage` 基本资料 tab，`changeNickname()`）；**修改密码在「设置 → 账号安全」tab**（`SettingsPage`，框架 0x0016）。★改密**不放在玩家资料里**——行业里资料是展示 / 装扮维度，改密属账号与安全；★并且**账号相关内容（账号 ID / 服务器 / 切换服务器 / 退出登录）统一只在「设置 → 账号安全」一处**：玩家资料页的「账号」tab 已整体删除，首页右侧玉牌也不再放「退出登录」，资料页只留一句指路文案（改密 / 切换服务器 / 退出登录去「设置 → 账号安全」）。登录页与注册页不提供这两个入口。★2026-11-14 复审补正：4.5.3 D 的「连接」tab 另有一枚「切换服务器」与当前服务器显示，那是**连接态快捷入口**（与「重新读取配置」同组），不是账号内容；「账号安全」tab 里的那一枚属于账号会话操作。两处职能不同，不属于「账号内容分散」。
- 失败分支必须逐条给出可读原因：`10003`（违规，附 `rule`：`-1`=格式 / ≥0=敏感词规则编号，**不回显原词**）、`10004`（已占用）、`10005`（冷却中，附 `cooldown_end` → 显示剩余时间）、`10006`（已有昵称，应走修改）、`10007`（尚无昵称）。
- 资料查询：`queryProfile(0)` 查自己、`queryProfile(playerId)` 查他人 → `profileReceived`。
- 退出登录：`logout()` → 回 `LoginPage`；服务端会按 `kLogout` 关连接，SDK 自动重连期间 UI 必须稳定停在登录页，**不得用缓存凭据自动重登**（清 `user_`/`pwd_` + 本地吊销 token + 预期断连标记，详见 5.1 末段）；切换服务器 → 断开 → `ServerSelectPage`。离线自检：`sgs_qt.exe --dump-logout` 断言 `logout.cached_after=0 / logout.ok=1`。
- 改密走框架 0x0016（**改密成功后框架吊销全部 token 并关闭全部连接**），入口在 **设置 → 账号安全 tab**，UI 必须提示"改密后将重新登录"并回到 `LoginPage`；**对局中禁止改密**（降级为 UI 约束，见 2.2）。
- 「记住密码」与退出登录互不影响：前者只预填登录页表单（5.1），后者只清会话凭据；取消勾选「记住密码」调 `SgsLoginPrefs.clear()` 立即删用户态文件。

### 5.4 公告（F-12、F-47）

- 首页 / 公告页：`refreshAnnouncements()`（0x1020）→ `announcementsUpdated`；条目字段 `id/title/content/publish_at`。★2026-11-14 复审补正：**模式大厅只读首页已拉取的缓存**（`gameClient.announcements`），不重复请求——原「首页/模式大厅/公告页各拉一次」与 4.5.3 B「首页与大厅都不轮询」自相矛盾；现以「首页进页拉一次 + 公告页进页/手动刷新」为准。★**公告页 / 首页公告按钮 = 客户端主动索取（新闻语义）**，与顶部滚动横幅是两套机制：**横幅只认服务端 0x1023 定时推送**，不读公告缓存、不随客户端启动补发。
- 推送：`announcementChanged(revision, enabledCount)`（0x1022）→ 大厅角标 + Toast "公告已更新" + **自动重拉**（`GameClient` 收到推送且已登录即发 0x1020，`AnnouncePage` 亦响应重拉）；点公告按钮进公告页查看即可。★2026-11-14 补正：原写「点击重新拉取」，弱于实现。★0x1022 只驱动公告页 / 大厅角标与自动重拉，**不驱动顶部滚动横幅**。
- 时间显示：`publish_at` 为 **epoch 毫秒**，对外显示按本地时间格式化（2.5 第 6 条：对内 epoch、对外本地时间）。
- **`AnnouncePage` 形态（第二轮重做，行业标准「公告 / 邮件」双栏）**：紧凑页头（左小牌匾「公告」+ 右侧「刷新 / 返回」）+ 左栏条目列表（标题 + 本地时间，头部给「共 N 条」，选中项 2dp 金边 + 左侧朱砂竖条）+ 右栏详情（标题 + 发布时间 + 分隔线 + 可滚动正文，正文超高只在详情区内部滚动）。★**不再挂 `TopBar`**（旧版本页头带个人中心卡 / 连接状态 / 功能图标组，与设置 / 排行 / 资料三页不统一，用户报「还是旧页面」）、★**不再有底部按钮行**；空态两处都给可读引导（无公告 / 未选中）。

### 5.5 聊天（F-48）

> 对局内聊天区 `ChatArea` 位于**右侧常驻**（宽 `chatW`，见 4.5.5），内边距 `pad=8`，控件间距 `gap=8`；模式大厅底部弹出的世界聊天面板（4.5.3 B，不再用右侧抽屉）与 **房间页右栏聊天框（4.5.4）** 复用同一 `ChatListModel` 与本节的频道口径，房间页只用一个聊天框（不做「出牌记录」上框），`[房间 / 世界]` 两枚 tab、输入行与只读规则按 5.5.3。

`ChatArea = (centerW, menuH, chatW, centerH)`；内边距取 `SgsTheme.size("gapMd")`（12dp）、控件间距取 `gapSm`（8dp）/ `gapXs`（4dp）主题令牌，均随 `SgsTheme.dp()` 缩放（★2026-11-14 复审补正：原写死 `pad=8 / gap=8`，与 F-68「所有区域按视口自适应、禁止写死尺寸」红线冲突，且与实现不符。★2026-11-16 间距令牌调档后括号内 dp 值同步更新，见 3.8.5 间距令牌表）。上方 ASCII 图为**分区结构示意**，下面是实际的响应式口径。

```
┌──────────────────────────────┐
│ 身份构成条  主 忠 忠 内 反 反 反 反 │  h = 40
├──────────────────────────────┤
│ 出牌记录框（BattleLog）      │  h = 0.42·剩余
│ 逐条滚动 · 最多 500 行        │
├──────────────────────────────┤
│ [ 房间 | 世界 ]  ← tab       │  h = 32
│ 聊天消息列表                  │  h = 余量
│ [ 输入框            ] [发送] │  h = 40
└──────────────────────────────┘
```

| 子区 | 位置（相对 `ChatArea`） | 尺寸（现行实现） | 早期基准（256×516，仅示意） |
|---|---|---|---|
| 身份构成条 `IdentityStrip` | 左 / 右贴 `pad`，顶贴 `pad` | `roleBarH(H) = clamp(round(0.05·H), 22, 34)`，**实参是整页高 H** | 240 × 40 |
| 出牌记录框 `BattleLogPanel` | 锚 `roleBar.bottom + gapSm` | `battleLogH(H) = clamp(round(0.34·H), 120, 260)` | 240 × 190 |
| 聊天框 `ChatFrame` | 锚 `battleBox.bottom + gapSm`，底贴 `ChatArea.bottom` | 吃剩余高度（不写死） | 240 × 254 |
| ├ Tab 页 | 顶部 | `SgsTabBar` 按内容自适应（`implicitHeight`），非固定 32dp | 240 × 32 |
| ├ 消息列表 | 中部 | 锚 `tab.bottom`（只读态锚独占提示行 `chatClosedHint.bottom`）→ `input.top` / `parent.bottom` | 240 × 170 |
| └ 输入行 | 底部 | `SgsTextField` + `GiltButton` 按内容自适应，非固定 40dp | 240 × 40 |

> ★**2026-11-14 复审定稿**：上表原按 `256×516` 静态基准写死 `40dp / round(0.42·R) / 32dp / 40dp`。第 4 章 4.5.5 四区几何与第 8 章对局页已按「全部尺寸是 W/H 的函数」定稿并有多章判据锁定，`layout.js::roleBarH/battleLogH` 与 `SgsTabBar` 自适应高度即该定稿的实现。**判定为改方案书而非改代码**：改代码会牵动 4.5.5 基准表与跨章几何判据，而静态基准本身违反 F-68；现把早期数值降为「仅示意」，以响应式公式为准。

#### 5.5.1 身份构成条

- **含义**：展示本局**身份配比**（公开信息），**不是逐座位身份**（隐藏信息）。顺序固定 `主 → 忠 → 内 → 反`，不对应座位号，不泄露 `role`。
- **数据源**：总体方案书 7.5 官方配置表 / 插件 `config/sanguosha_rooms.json::identity_table`（`3: 主1忠0反1内1` … `8: 主1忠2反4内1`）。当前客户端 `sgs_core/data/` **没有这份文件**（G-13 已核对），故本期用 `qml/js/identity_table.js` **纯展示镜像表**，并按 2.5 的差集纪律加一条静态检查：枚举插件 `identity_table` 与本表键集合求差集，差集非空即 FAIL（A.6 登记项 A-03）。
- **渲染**：`seat_count` 个 `RoleBadge`（自绘，主/忠/反/内 + 身份色），按 7.5 表展开；标签边长 `clamp((chatW-16-7·4)/8, 20, 26)dp`，基准 26×26，间距 4dp；窄屏（4.5.5 断点）降到 20×20 / 间距 3dp。
- **交互**：hover 显示"本局共 N 人：主公 1、忠臣 2、内奸 1、反贼 4"；点击不展开逐座位身份。

#### 5.5.2 出牌记录框

- 数据：服务端 `GameLogPush`（0x1112）中文战报 → `GameClient` 解析 `seq/text` → `ChatListModel::appendBattleLog()`（`kind=BattleLog`），UI 只读模型、零本地生成。★2026-11-14 复审补正：原写「`EventFxLayer` 本地生成（10.2 方案 B）」，该组件从未落地（`GamePage` 只有一个 `enabled:false` 占位），`S10_ch5_测试与验收.md` §7 早已判定「改方案书」但正文未同步，本轮补正。
- 行数与顺序：`ChatListModel::kMaxRows = 500` 是**聊天 / 系统 / 战报共享的全模型上限**（`appendMessage` 统一裁剪），不是战报独立缓冲；`ListView.onCountChanged → positionViewAtEnd()` 按**到达顺序**滚到底。★2026-11-14 补正：原写「最多 500 行，按 `seq` 顺序」——模型 `roleNames()` 无 `seq` 角色（8 个字段见 5.5.3），push 的 `seq` 只用于 `gameLogReceived` 信号计数，不参与排序；引入 `seq` 角色仅为满足一句旧表述无实际收益，故改文档而非加字段。
- 视觉：左侧 3dp 类型色条、无昵称前缀；与聊天消息用不同底色区分。
- 后续：战报内容扩展 / 独立缓冲属增强项，入口不变、UI 零改动（原「服务端补发 GameLogPush 待办 S-5」已落地）。

#### 5.5.3 聊天框与 tab

| Tab | 频道串（`sendChat(channel, msg)` 必须显式传） | 说明 |
|---|---|---|
| 房间 | `room:<roomId>`（框架 `kRoomChannelPrefix = "room:"`，`roomId` 来自 `gameClient.roomId`） | 默认 tab；仅房内成员可见；PVE 无框架房间时禁用该 tab——★2026-11-14 补正：**初始化即自动落世界 tab**（`onHasRoomChannelChanged` + `Component.onCompleted`），点击房间 tab 另给「PVE 无房间频道，请用世界聊天」提示，避免首帧停在空房间 tab 而发送已回落 `__world__` 造成频道错位 |
| 世界 | `__world__`（框架 `kWorldChannelId`） | 全服；有 world 冷却（框架侧） |
| 私聊 | `dm:<lo>:<hi>`（`lo/hi` 为双方 playerId 升序） | **本期不做 tab**，保留 `ChatListModel` 分流能力与入口占位（5.5 / V5-6） |

- ★**频道串必须显式传权威值**：`ChatService::sendMessage` 把 `channel` 原样发到框架；框架黑盒用例 C-01/C-02/C-03 已确认只有 `__world__` / `room:<id>` / `dm:<lo>:<hi>` 有效。`GameClient::sendChat()` 空 channel 回落**已修复**为权威串（`toPlayer!=0` → `dm:<lo>:<hi>` 双方 playerId 升序，否则 `__world__`；`MockGameClient` 同口径，登记项 C-01 已关闭）；UI 仍应显式传频道串、不依赖回落。
- `allow_chat=false`（`roomInfo.allow_chat`，F-16）→ **隐藏输入行**，消息列表仍可见（只读）+ 显示「本房已关闭聊天」；世界 tab 不受房间配置影响。★2026-11-14 复审补正：只读提示必须**独占一行**（`chatClosedHint`），消息列表锚其底边；旧实现两者同锚 tab 底边，提示压在消息首行上（M-6 取证实测，静态「字样存在」判据漏检）。
- Tab 未读红点、消息自动滚到底、发送按钮禁用态（空串 / 冷却中）、`timestamp` 本地时间格式化（2.5 第 6 条）。
- 数据模型：`chatMessages`（`ChatListModel`：`channel/senderId/senderName/message/timestamp/timeText/kind/system`）；按 `kind` 分流：`Chat` → 聊天框；`System` → 聊天框系统行；`BattleLog` → 出牌记录框。★2026-11-14 补正：`dm:` 私聊与 channel 为空的系统行走 delegate 兜底分支，会同时出现在两个 tab（本期不设私聊 tab 的既定占位行为），不视为频道混流。
- 身份构成条的 hover 配比摘要以**全局 Toast** 呈现（`AppUi.toast(IdTable.summary(...))`），不另做就地 tooltip（2026-11-14 补正措辞）。

### 5.6 验收步骤

| 编号 | 验收项 | 方法 | 通过判据 | 自动/人工 |
|---|---|---|---|---|
| V5-1 | 真机登录 | 见本节 | GUI 客户端选服务器→建连→注册/登录→进 `ModeSelectPage`，个人中心显示昵称与积分 | 自动+人工 |
| V5-2 | 异步顺序 | 见本节 | 抓包/日志确认 VersionCheck(0x0002) → Login(0x0010) 顺序正确，无"未连接即发登录" | 自动+人工 |
| V5-3 | 错误提示 | 见本节 | 构造失败：错误密码、昵称违规、昵称占用、昵称冷却——四类均给出正确中文提示且带码值（调试模式） | 自动+人工 |
| V5-4 | 版本门禁 | 见本节 | 改低 `SGS_CLIENT_VERSION` 重新编译，GUI 弹升级对话框并阻断重连 | 自动+人工 |
| V5-5 | 公告 | 见本节 | 服务端改 `announcements.json` 触发热加载，GUI 收到 0x1022 角标，进入公告页内容正确、时间本地化 | 自动+人工 |
| V5-6 | 聊天 | 见本节 | 房间 / 世界两个 tab 收发正常（频道串 `room:<roomId>` / `__world__`）；私聊保留 `ChatListModel` 分流能力但不设 tab；`allow_chat=false` 时输入行隐藏、列表只读可见 | 自动+人工 |
| V5-7 | 改密 | 见本节 | 改密后连接被关闭，UI 提示重登，回到登录页 | 自动+人工 |
| V5-8 | 聊天两框与 tab | 房间 / 世界切换、发消息、`allow_chat=false`、3…8 人各一局 | 上框只显战报、下框只显聊天；频道串为权威值；关闭聊天时输入行隐藏但列表只读可见；身份构成条标签数 == `seat_count`、按 7.5 配比展开、不出现逐座位身份 | 自动+人工 |
| V5-9 | **账号按服务器隔离** | 用同一账号在两个不同服务器条目分别登录 / 注册 | 账号互不影响；切换服务器后登录页显示新的服务器显示名；未建连时登录按钮禁用 | 自动+人工 |
| V5-10 | 注册页链路 | 在 `RegisterPage` 填账号/密码/昵称并注册 | `registerAccount()` 后等 `loggedIn` 再 `createNickname()`，进首页时昵称已就绪；不出现"未连接即发注册" | 自动+人工 |
| V5-11 | 改密 / 改昵称 / 账号内容入口位置 | 在登录页、注册页、玩家资料页、设置页、首页分别查找入口 | 登录页与注册页**无**改密 / 改昵称入口；改昵称只在**玩家资料页**、改密只在**设置「账号安全」tab**；**账号 ID / 服务器 / 切换服务器 / 退出登录只在设置「账号安全」一处**（玩家资料页只剩 2 个 tab、无账号内容，首页玉牌只有 4 枚无退出登录）；改密表单标签列对齐、三行输入框等宽（「确认密码」不被输入框覆盖）；改密后 token 吊销、连接关闭、提示重登并回登录页 | 自动+人工 |
| V5-12 | **域名 / IP 双支持** | 分别用 `192.168.1.10` 与 `game.example.com` 建连 | 原样交给 SDK，UI 不拼接协议前缀、不做 DNS 预解析；两种均可完成登录 | 自动+人工 |
| V5-13 | **版本校验先于登录** | 抓包走一遍「点服务器名 → 登录」 | `connected` → `VersionCheck(0x0002)` → `versionChecked(true)` → 才发 Login；校验未完成时登录按钮禁用；两层不通过均弹模态升级框且零 Login 请求 | 自动+人工 |
| V5-14 | 配置路径优先级 | 依次放置 `SGS_CONFIG_DIR` / `AppConfigLocation` / 安装根 `config/` 三份不同 `servers.json` | 按 1.4 四级顺序命中（用户态优先、安装根出厂基线只读副本再次）；内嵌默认仅在三者全缺时启用且与出厂默认同内容（本地服务器 / 127.0.0.1 / 7777 / 7778）；写入只落用户态（唯一例外） | 自动+人工 |
| V5-15 | 服务器名不暴露连接串 | 逐页检查登录 / 注册 / 首页 / 模式大厅 / 对局菜单栏 | 只显示 `name`；调试模式下 host/port 仅 StatusBar 可见，不出现在任何业务文案 | 人工 |
| V5-16 | **登录页行业标准（8 项）** | 逐项核对 4.5.2 A（两档分辨率） | ① 无「设置」按钮（只有「切换服务器」）；② 状态信息在**右下角单行**且用「·」分隔；③ 牌匾标题无上下小圆弧；④ 账号 / 密码为「标签 + 输入框」且行间与按钮前有呼吸间距；⑤ 无「账号不存在时自动注册」；⑥ Tab 依次切换 账号→密码→登录→记住密码→注册新账号；⑦ 记住密码居左 / 注册新账号居右同一行；⑧ 卡片高度贴合内容、无大片空白 | 自动+人工 |
| V5-17 | **记住密码真实生效** | 勾选后登录成功 → 退出登录 → 再进登录页 | 账号与密码**自动预填**；不勾选时清空；`logout()` 后**不自动登录**（仍停在登录页）；用户态 `login.json` 存在且不在源码树 / 安装根 | 自动+人工 |

#### 5.6.1 2026-11-14 全面复审修订说明（代码与方案书同步）

> 本轮逐条比对第 5 章实现与本章正文，凡「代码真缺陷」一律**改代码 + 同批补 L1 判据**；凡「字段名 / 数值 / 表述偏差、前后文矛盾、早期静态基准与响应式定稿冲突」一律**改方案书**并在此登记理由。判据见 `tests/check_s10_ch5.py::check_ch5_review()`（V5-1e…V5-20k 共 12 条判据，其中 `V5-6l` / `V5-6m` 按 GamePage / RoomPage 双页各 2 项断言，合计 **14 项**，L1 由 86 → **100**）。

| # | 差异 | 处置 | 理由 |
|---|---|---|---|
| D5-1 | `SgsServerConfig` 四级读取只做了三级（两个用户态路径被合并成二选一） | **改代码** | 1.4「启动读取顺序」与 V5-14 明文要求 `SGS_CONFIG_DIR → AppConfigLocation → 安装根 → 内嵌`；设了环境变量但文件缺失时旧实现直接掉到出厂基线，丢了用户日常配置 |
| D5-2 | 解析失败 / 非法条目只写 `qWarning`，无 Toast；读取侧只校验 `name/host/port` | **改代码** | 1.4 明文要求「逐条跳过并 Toast『服务器列表有 N 条配置无效，已忽略』」；缺 `transport/wsPort/wsHost` 校验会把错值一路带到 `connectToServer()` |
| D5-3 | `reachable` 只有失败写 `false`，成功写 `true` 全仓零调用 | **改代码** | 1.4 定义其为「上次连接结果，供在线绿点」，旧实现下绿点恒灰，控件从未生效 |
| D5-4 | 两层版本校验后仍可点服务器名重连（模态关闭即失效） | **改代码** | 5.2 两层均要求「阻断重连」；`AppUi.qml` 注释本就承诺 `versionBlocked` 置位后不再发起连接，补双守卫兑现 |
| D5-5 | 登录页右下角状态行无 `width` / `elide` | **改代码** | 4.5.2 A「单行、不挤占卡片」与验收文档 §6.3 承诺的 `elide` 兜底都没落地；`versionBlocked` 长文案会溢出窗口 |
| D5-6 | 注册页卡片仍写死 `panelH`（C5-1 陷阱只修了登录页） | **改代码** | 同类表单、同类缺陷，表单下方大片空白；按登录页同口径改内容自适应 |
| D5-7 | 记住密码实际落 `login_prefs.json`，方案书写 `login.json` | **改代码** | 方案书 4.5.2 A / 5.1 与 M-17 判据均以 `login.json` 为准，且它是权威文档；改 1 处文件名比改 4 处文档更不易分叉 |
| D5-8 | 「本房已关闭聊天」提示与消息列表同锚 tab 底边，两页叠字 | **改代码** | 5.5.3 要求「提示 + 列表只读可见」，叠在一起两者都读不清；M-6 截图实测暴露 |
| D5-9 | PVE 首帧停在空房间 tab，发送却回落 `__world__` → 自己看不见自己的消息 | **改代码** | 5.5.3「PVE 无框架房间时禁用该 tab」；仅点击时拦截不满足 |
| D5-10 | 4.5.1 仍写「顶部状态条」，与 4.5.2 A / 5.1「右下角单行」冲突 | **改方案书** | 2026-11-13 用户定稿已改右下角，4.5.1 是旧表述残留 |
| D5-11 | 5.1 写 `addServer()/updateServer()/removeServer()/reload()` 四方法；1.4 / 5.1 写 `QSettings` 存 `lastServerId`；1.4 出厂表写 `srv_local_default` / `defaultId=""` / 不预置 `lastUsed` | **改方案书** | 均为字段名 / 数量 / 数值偏差：实现是 `upsertServer()` 等 7 个 `Q_INVOKABLE`、用户态 JSON 的 `defaultId/lastUsed`、`srv_01`；功能等价且更自洽 |
| D5-12 | 5.3 与 4.5.3 D 对「切换服务器」是否只在一处自相矛盾 | **改方案书** | 连接 tab 那枚属连接态快捷入口，与账号会话操作职能不同，写清边界即可，不宜删按钮 |
| D5-13 | 5.4 写「首页/模式大厅/公告页各拉一次」「点击重新拉取」；4.5.3 B 写世界聊天也受 `allow_chat` 约束 | **改方案书** | 实现为「首页拉一次 + 大厅复用缓存 + 0x1022 自动重拉」「世界频道不受房间配置影响」，且与 4.5.3 B「都不轮询」/ 5.5.3 一致；旧句为过时或互相打架的表述 |
| D5-14 | 5.5 几何表按 `256×516` 写死 `40dp / 0.42·R / 32dp / 40dp`；5.5.2 写「EventFxLayer 本地生成、按 `seq` 顺序、战报 500 行」；4.5.5 断点写 `chatW` 下限 200dp | **改方案书** | 4.5.5 四区与第 8 章已按 F-68「尺寸全是 W/H 的函数」定稿且跨章判据锁定，`layout.js::roleBarH/battleLogH` 与自适应 Tab 高度即定稿实现；改代码会牵动多章基准。`EventFxLayer` 从未落地、`ChatListModel` 无 `seq` 角色、`kMaxRows` 是全模型共享上限，均为表述偏差。`chatW` 下限实现与本节算例同为 220dp |
| D5-15 | 4.5.1 页头「当前配置路径」显示的是**写回目标** `userPath`，四级回落时用户看到的路径与实际读到的文件不一致（M-13 截图取证发现） | **改代码 + 改方案书** | 新增 `SgsServerConfig.activePath`（只读，记本次 `load()` 实际命中文件）；页头改显实际命中路径，无命中才回落写回目标；4.5.1 表格同步写明口径，判据 `V5-1h`。若只显示写回目标，M-13 的第 2 级回落取证会误判成「仍在读第 1 级」 |

---

## 6. 首页模式选择、模式大厅与房间（F-07…F-11、F-14…F-19、F-46、F-48）

### 6.1 首页模式选择与模式大厅（F-07、F-08、F-10、F-46、F-73）

- **两级分工**：大类大按钮在 `ModeSelectPage`（4.5.3 A），大厅三页签 / 房间列表浮层 / 建房 / 快速加入 / 精确查询在 `ModeLobbyPage`（4.5.3 B）；两者**不共用一个页面**，也不共用一个三栏仪表盘（★2026-11-12 信息架构修订：首页入口 = 右侧竖排大类大按钮，场次收进大厅顶部页签）。
- **模式列表**：`getModeInfo()`（0x1040）→ `modeInfoReceived(modes)`，条目 `mode_id/display_name/min_seats/max_seats/default_cfg`。★UI 必须**按服务端下发的模式列表渲染**（首页大按钮按 `category` 归并、大厅页签按场次展开），禁止硬编码三个模式——后期加玩法模式（1v1 / 欢乐成双）时首页自动出现对应大类入口或页签（对应约束④）。
- **房间列表**：`refreshRoomList()` → `roomList`（`VariantListModel`，字段 `room_id/category/current_players/max_players/state/encrypted/locked/label`），在 `ModeLobbyPage` 的 `GiltFrame` 浮层内渲染。
  - label 内含 `;mode=<mode_id>` 子串（12.4.1 契约），UI **解析出自定义房名用于显示，不透出该子串**，可解析模式用于过滤/图标，但**禁止**依赖 label 做唯一匹配（CI 用 `--room-id` 方案的教训：label 匹配有歧义）。
  - 排序/过滤在客户端本地做（模型数据量小），不新增协议；「显示等待中的房间」为本地筛选开关。
- **精确查询**：`queryRoom(roomId)` → `roomQueried`（回 `state/in_game/allow_chat/allow_spectate/seats`，供 6.3.1 状态段与座位表使用）。
- **快速加入**：`quickJoin("sanguosha_identity")`。★该形参语义是**框架 category**（`RoomService::quickJoin(const QString& category)` → `QuickJoinRequest{1=category}`；框架 `RoomEngine::quick_join` 按 `r->category() != category` 精确匹配，只选非满 / **非加密** / 未锁 / PREPARING 房、且排除本人曾逃跑过的房间）；基线 `GameClient::quickJoin` 形参名为 `label` 且默认空串，**传 label 或空串都会匹配失败**，UI 必须显式传 `sanguosha_identity`（`plugin_main.cpp::kCategoryIdentity`），并在第 6 章按 **C-08** 把客户端形参语义改准、Mock 同步。
- ★**无可加入房间不自动建房**：`RoomEngine::quick_join` 在遍历后 `if (!picked) return err_code::RoomNotFound`（`src/net/protocol_constants.hpp:150` = **2001**），`QuickJoinResponse.error_code` 原样回给客户端；框架不创建房间、插件不改该行为。`quickJoinFinished(false, 2001)` 时 UI 弹中文提示「暂无可加入的房间，是否创建房间？」+「建立房间」直达按钮（带当前默认参数打开 6.2 对话框），**不静默、不轮询、不自动重试、不自动建房**（V6-23）。
- **房间行状态与加密**：`roomList` 的 `encrypted/locked/state` 三键按 4.5.3 B 呈现——加密行显锁徽且加入时弹 `PasswordDialog`（`joinRoom(id,pwd)`），`state=1` 或 `locked=true` 显「游戏中 / 已锁定」且「加入」禁用；密码三类回执 `WrongPassword` / `PasswordTooLong` / `RoomLocked` 给中文提示。
- **★首页与模式大厅都不轮询**：模式列表进首页拉一次缓存，房间列表进模式大厅拉一次 + 手动刷新；公告 / 排行仅在进入对应页或手动刷新时拉取。

#### 6.1.0 场次级配置规则与用户可设参数白名单（★普通场 / 人机对战 / 竞技场分治）

**配置源**：`examples/sanguosha_cpp_plugin/config/sanguosha_rooms.json` 下**每个 `mode_id` 一份独立配置节点**（`identity_normal` / `identity_pve` / `identity_arena`），由 `config_loader.cpp::find_mode_config()` / `build_default_config()` 按 `mode_id` 读取；`handle_get_mode_info`(0x1040) 返回 `ModeRegistry::all_modes()` 全集（`mode_id/display_name/min_seats/max_seats/default_cfg`），**首页大按钮与大厅页签的数量、名称全部由该列表驱动，禁止硬编码**（V6-1）。后续新增新手场 / 进阶场 / 高分局等，只需新增一个 `mode_id` 配置节点，普通场逻辑与 UI 组件零改动。

| 场 | `mode_id` | 配置节点 | **暴露给用户的参数入口** | **仅管理员（服务端配置文件）设定** | 本期 |
|---|---|---|---|---|---|
| **身份局普通场** | `identity_normal` | `sanguosha_rooms.json.sanguosha_identity.identity_normal` | 房间名、人数、出牌时长、允许聊天、允许旁观、加密开关 + 密码（6.2 / 6.3.1） | **武将包 / 卡牌包 / 点将 / 禁将、等级 / 积分准入、同 IP 处置、VIP 与高级房**；只读「将池」`PackPanel` 仅展示结果，无勾选 / 开关 / 编辑 | 实现 |
| **人机对战（单机）** | `identity_pve` | `.identity_pve` | 人数、出牌时长、**武将包、卡牌包、点将、禁将**（`PveSetupDialog`，7.1） | **积分 / 等级 / 准入（全站红线）**、AI 命名 / 难度、身份配比（`.identity_table`，按人数随机分配座位，**本人不得固定为主公**）、`max_rounds` | 实现 |
| **竞技场** | `identity_arena` | `.identity_arena` | **无**（系统匹配自动建房，`seat_count` 锁定 5，不提供人数 / 时长 / 包类 / 积分输入） | 同上 + 积分门槛（`10011`） | 占位「敬请期待」 |
| 后续场次（新手 / 进阶 / 高分局…） | 新增 `mode_id` | 各自独立节点 | **按各场白名单（后续定）**：可与之不同（例如进阶场不暴露人数 / 出牌时长） | 同上 | S-17 |

**★三条硬红线（全站）**

1. **积分 / 等级 / 准入类参数一律不暴露给用户修改**，任何场次、任何页面、任何对话框都不得出现输入 / 下拉 / 开关；由服务端按账号 `getScore()` / `getPlayerProfile()` 校验，失败给中文原因（普通场 `on_before_player_enter_room` 拒绝，竞技场 `10011`）；配置键与钩子校验由 **S-15** 在插件层增补，`sanguosha_rooms.json` 当前尚无该节点。UI 只读展示积分时按 `PlayerInfoCard` 实际字段，不编造等级 / 称号 / 胜率。
2. **普通场点将 / 禁将 / 武将包 / 卡牌包由服务器统一分配与设置**，仅管理员在服务端配置文件修改，**永久不提供用户选择入口**（含禁用态占位）；用户只能看到只读结果。
3. **人机对战是单机会话**，其余座位全是 AI，故上表第二行的包类 / 点将禁将**必须提供用户入口**；这与普通场的「服务器统一分配」不冲突，两者按 `mode_id` 隔离，不得共用一套控件或一套默认值。

**★入口白名单的数据驱动机制**：`0x1040` 当前 `ModeInfo` 未下发"可暴露参数"标记，本期按上表在 6.2 / 7.1 分别实现两套独立对话框，QML 内**禁止**写 `if (mode_id === ...)` 分支堆叠——用 `SgsModeUiPolicy(mode_id)` 读**安装根 `config/mode_ui.json`**（源码树 `resources/config/mode_ui.json` 是唯一核心源，随安装以只读副本落盘，见总体方案书 2.6.5）取白名单与默认值；文件缺失 / 字段非法时回落代码内默认白名单（与出厂基线同内容），不崩溃、不编造参数；**S-17**（后续扩展）在 `ModeInfo` 增 `ui_exposed_params[]` 后只换一个绑定，页面零改动。新增场次 = 加配置节点 + 加一行白名单，**不改 QML、不改主框架**。★`mode_ui.json` 属**随安装分发的只读配置**，不在 qrc、不由程序写入；改动一律先改源码后按 2.6.1 重新安装，用户运行时不得修改。★PVE 用户设置值（7.1.2）**不入 `mode_ui.json`**，只落用户态。用户本次会话的设置值属**运行时用户数据**，落 Qt `QSettings` / `QStandardPaths::AppConfigLocation`（或 `SGS_CONFIG_DIR`），**不在安装根内、不属总体方案书 2.6.5 的安装落盘清单**；不写源码树、不写安装目录、重装不覆盖（与 2.6.5 只读/可写划分一致）。

#### 6.1.1 首页入口按钮样式（★对标游卡十周年主界面）

**官方形态**：全屏国风立绘 + 动态壁纸做底；**中间横排 5 张大幅模式海报卡**（武将列传 / 身份 / 统率三军 / 欢乐成双 / 国战），卡上是手绘场景与书法模式名；**右上 6 枚功能按钮**（助手、录像、信件、音量、设置、返回）；左上「三国秀」展示昵称 / 等级 / 称号 / 文功 / 武勋；底部活动与公告位。

**本工程对标（位图白名单不放宽 → 全部自绘）**：

> ★**2026-11-13 信息架构三次修订（用户定稿，代码已落地，本节为准）**：用户实测反馈「取消顶层标题栏，不符合三国杀风格，改为所有按钮竖着排放在右侧」——
> ① 首页**取消顶部横排标题栏**（`TopBar` 不再用于首页），大类入口**移到画面中央**；
> ② 全部功能按钮改为**右侧竖排一列「玉牌」**（`SgsSideAction`）：对局录像 / 公告 / 排行榜 / 设置；
> ③ **音量按钮移除**，三组音量并入「设置 → 音频」tab；
> ④ 公告滚动横幅由**底部上移到顶部**，去掉红色「公告」印章（6.1.1 表内口径同步）；
> ⑤ 玩家资料卡保留但重做样式（圆形金环头像徽 + 朱砂竖签 + 「点击管理资料 ›」）。
> 旧「右上 6 枚功能按钮 / 底部公告位 / 右侧竖排大类大按钮」表述全部作废。
>
> ★**2026-11-13 第二轮修订（用户实测后定稿）**：⑥ 玉牌由 **5 枚收敛为 4 枚**——「退出登录」从首页删除，账号操作统一只在设置页「账号安全」；⑦ 公告横幅**不再独占一行**，改贴资料卡右侧、**同一行居顶、无外框**。

| 元素 | 官方 | 本工程实现 | 视觉等价手段 |
|---|---|---|---|
| 大类大按钮 | 中间横排模式海报卡（按大类合并入口） | **画面中央**竖排 `GiltFrame` 金框大按钮 + 卡内 `InkScene` 局部水墨 + 书法大类名 + 「N 个场次」小字（`Column` 垂直堆叠，两行不相撞）+ hover 上浮金边 | 用**牌匾层次 + 书法字**替代立绘的信息层级，配色与描边全走主题包；不做假立绘；场次细节移入大厅页签 |
| 右侧功能列 | 右上 6 枚立体金图标横排 | **右缘竖排 4 枚** `SgsSideAction`「玉牌」（暗棕玉牌 + 左侧朱砂竖签 + 圆形图标徽 + 文字 + 副标题 hint），顺序 **对局录像 / 公告 / 排行榜 / 设置**，整列垂直居中；点击经 `runAction(id)` 显式分发 | ★**音量不再单独放置**（用户定稿：移进设置）；★**无「退出登录」**（账号操作只在设置页「账号安全」一处）；官方的「助手 / 信件 / 商城 / 三国秀 / 活动 / 战功」主框架无能力，**不设占位假入口**；★模型只放纯数据（`id/iconId/label/hint`），**禁止函数成员**——JS 数组作 Repeater 模型会把函数丢掉，点击静默失效（2026-11-12 实测）；副标题列宽钉死为「玉牌内宽 − 图标徽 − 间距」并 `elide`（1024 下走省略号，不被右缘切半字） |
| 左上个人中心 | 三国秀 5 项资料 | 金框小卡重做：**圆形金环头像徽**（零位图剪影）+ 昵称 + 积分 + 「点击管理资料 ›」+ 未设昵称红点 + 左侧朱砂竖签 | 服务端只有 `nickname`/`myScore`，**不显示**等级/称号/文功/武勋（不编造字段）；点击进 `ProfilePage`（4.5.3 C），**卡内不再承载改密、也不显示账号 ID / 服务器 / 退出登录** |
| 顶部公告位 | 活动运营横幅（官方在底部） | **与左上资料卡同一行、居顶**的单行滚动横幅 `SgsMarqueeBar`（`flat`，无外框）：喇叭图标 + 金色「公告」二字 + 竖分隔线 + 滚动正文；`0x1022` 未读只用小朱砂圆点 | 走 `gameClient.bannerText`（**只认 0x1023 服务端定时推送**，客户端启动不补发）；**无推送不显示、不占位、不兜底欢迎语**；★**不再有红色背景印章、不再贴 StatusBar、也不再独占一行**（用户定稿）；正文**每轮从右缘外进入**，匀速左移出左缘，满 `bannerRepeat` 轮收起 |

**布局坐标（公式 + 基准 1280×800，禁止写死）**

| 元素 | 公式 | 基准值 |
|---|---|---|
| 大类大按钮 | `btnW = clamp(round(0.17·W), 180, 260)`；`btnH = clamp(round(0.09·H), 64, 92)`；纵向 `gap = clamp(round(0.02·H), 16, 28)`；**水平 + 垂直居中** | 218 × 72，gap 16 |
| 断点 | `W < 1100` → `btnW` 取下限 180、`gap=16`；`W > 1800` → 按钮上限 260，多出宽度进 letterbox（4.5.5），**不拉宽按钮** | — |
| 右侧功能列 | `w = clamp(round(0.13·W), 132, 190)`；`h = clamp(round(0.072·H), 48, 66)`；间距 `clamp(round(0.012·H), 8, 14)`；右缘 `padX=16`，整列**垂直居中** | 166 × 58，gap 10 |
| 顶部一行 `topRow` | `top: parent.top + padY`，左右 `padX`，高 `profileBadgeH(H) = clamp(round(0.11·H), 72, 100)`；**资料卡在左、横幅在右，都是它的子项** | 88 |
| 左上个人中心 | `w = profileCardW(W) = clamp(round(0.22·W), 240, 320)`；高 = `topRow.height`；位于 `(padX, padY)` | 282 × 88 @ (16, 20) |
| 顶部公告横幅 | `SgsMarqueeBar`：`left: profileCard.right + gapMd`、`right: topRow.right`、`top: topRow.top + gapXs`，高 `min(marqueeH, topRow.height)`，`flat: true` | 宽 `W - 2·padX - 282 - gapMd` ≈ 934 × 24 |

**按钮状态矩阵（与 3.8.5 / 8.8.1 同一套纪律）**

| 状态 | 表现 |
|---|---|
| 默认 | `GiltFrame` 双线金边 + 暗棕底 + 书法字米黄 + 底部势力色细条 |
| hover | 图标按钮（★#190 第五轮定稿）：**禁上浮**（菜单栏贴顶会撞），金边 `opacity 0.7→1.0` + **`SgsTooltip` 文字提示**（挂 `window.contentItem` 顶层、300ms 延迟，不被父级 `clip` 裁切；显示前、锚点变化、自身尺寸变化、窗口尺寸变化时均以**当前 `contentItem` 坐标系命令式重算并越界翻转**），**120ms 纯属性动画**（3.7.4 性能红线）；文字按钮（`GiltButton`，含次按钮）：描边转 `gold.bright` 并加粗到 `borderThick` + 亮层 `0.16`，120ms |
| 按下 | 明度 −8%，**尺寸与命中区恒定**（不缩图标，对标官方曾出现的边缘点击落空缺陷） |
| 选中 | 2dp `gold.bright` 金描边 + 底部 3dp 朱砂条 |
| 键盘焦点 | 金虚线外框（无障碍） |
| 竞技场占位（「敬请期待」） | ★2026-11-12 修订后首页无竞技场按钮（旧「模式卡降饱和 + 敬请期待印章、点击进 `MatchPage`」表述作废）：占位入口 = **大厅「竞技场」页签**，页签内容内嵌 `ArenaSoonPanel`（`showBackButton:false`），与 `MatchPage` `comingSoon` 同一 `GiltFrame` 牌匾构图（7.2）；**不调用 `startMatch()`、不排队计时、不进入匹配流程** |
| 数据驱动 | 大类大按钮与大厅页签的数量 / 名称 / 人数范围全部来自 `0x1040` `modeInfo`（大按钮按 `category` 归并、页签按 `order` 展开）；新增模式自动多一枚按钮或页签，**UI 零改动**（V6-1） |

#### 6.1.2 大厅功能与服务端能力对齐表（★逐项核对）

**核对方法**：以服务端插件 `kHandlerTable`（`plugin_main.cpp:3771`）、框架房间服务与 `GameClient` 的 `Q_INVOKABLE` 全集为清单，逐项确认「有 UI 入口 / 无入口 / **主框架管道具备但插件未实现**」，不得把插件未实现记成框架不支持。

| # | 服务端能力 | 消息 / 接口 | UI 入口 | 落位 | 结论 |
|---|---|---|---|---|---|
| 1 | 查询模式列表 | `0x1040` `getModeInfo()` | 首页大类大按钮 + 大厅三页签 | 6.1 / 6.1.1 | ✅ |
| 2 | 查询房间（精确） | `0x1042` `queryRoom(roomId)` | 模式大厅「精确查询」输入框 | 6.1 | ✅ |
| 3 | 房间列表 | 框架 `refreshRoomList()` | 模式大厅金框浮层 + 手动刷新 | 6.1 / 4.5.3 | ✅ |
| 4 | 创建房间（含**加密房**与**建房参数落地**） | 框架 `CreateRoomRequest{2=max_players,3=encrypted,4=password,6=label}`；建房即时生效项只有人数 / 房名 / 模式 / 加密与密码（**C-07 已落地**）；`play_time_sec` 虽进 `metadata` 但插件 `onRoomCreated` 用 `build_default_config()` 重建、**不解析该键**，`allow_chat` / `allow_spectate` 建房请求无字段 | 模式大厅「建立房间」对话框：房间名 / 人数 / **出牌时长 / 允许聊天 / 允许旁观** / **加密开关 + 密码框（≤32B）**；后三项经 **C-11** 进房后 `0x1046` 落地 | 6.2 / **C-07 / C-11 / S-13** | ✅ 加密开关与密码框**已可用**（`mode_ui.json` 的 `identity_normal.exposed` 含 `encrypted`/`password`，C-07 已落地）；出牌时长 / 允许聊天 / 允许旁观三项经 **C-11** 进房后 `0x1046` 落地，下方显「进房后生效」说明 |
| 5 | 加入房间（含密码） | 框架 `JoinRoomRequest{1=room_id,2=password}`、`joinRoom(id,pwd)` 已落地 | 单击指定房间行 → `encrypted=true` 时弹 `PasswordDialog` → `joinRoom(id,pwd)`；`locked=true` / `state=1` 行「加入」禁用 | 4.5.3 B / 6.1 | ✅ |
| 6 | 快速加入 | 框架 `QuickJoinRequest{1=category}`（按 category 精确匹配，排除加密 / 锁定 / PLAYING / 满员 / 曾逃跑房）；无匹配返回 `RoomNotFound(2001)`，**不自动建房** | 模式大厅**浮层底部操作区**「快速加入」（4.5.3 B，2026-11-12 由页面右下迁入金框内）→ `quickJoin("sanguosha_identity")`；失败弹中文提示 +「建立房间」直达按钮 | 6.1 / **C-08** | ✅ 参数语义修正后生效 |
| 7 | 离开房间 | 框架 `leaveRoom()` | `RoomPage` 返回（对局中二次确认） | 6.3 | ✅ |
| 8 | 准备 / 全员就绪 | 框架 `setReady()` / `allReady` | `RoomPage` 准备按钮 + 房主开局启用条件 | 6.3 | ✅ |
| 9 | 房主开局 | `0x1044` `startGame()` | `RoomPage` 房主「开始游戏」 | 6.3 | ✅ |
| 10 | 改房间配置 | `0x1046` `updateRoomConfig(patch)` | `RoomPage` 房主设置面板（人数 / 出牌时长 / 允许聊天 / 旁观） | 6.3 | ✅ |
| 11 | 踢人 | `0x104E` `kickPlayer(seat)` | `RoomPage` 每个非己座位的踢人按钮 | 6.3 | ✅ |
| 12 | 房间事件推送 | `0x1048`（**11 类**：`PlayerJoin=1`…`RoomDismiss=10`、`RoomTimer=11`，含 `AskLeave=8` / `KickSuggest=9` 防占座单步直出） | Toast / 提示条 + 座位标记同步 + 三段式降级交互 | 6.3 / **6.3.1** | ✅ 补齐 OwnerChanged / 8/9/10/11 行为；★`SameIpMark` 的 `same_ip_with[]` 基线未解到座位，逐座位角标按 **C-09** 补齐，补齐前只显房间级提示条 |
| 13 | **房间基本信息 + 用将 / 用牌** | `roomInfo`（实测 11 键：`room_id/mode_id/seat_count/max_players/play_time_sec/label/locked/owner_seat/is_same_ip/allow_chat/allow_spectate`）；房间状态另取 `roomList` 行的 `state/encrypted` 与 `roomQueried` 的 `state`，**`roomInfo` 内无 `state`/`encrypted` 键**；★`hero_packs[]/card_packs[]` 是插件 `sanguosha_rooms.json` 的**系统锁定项**但协议 `GameConfigBrief`/`QueryRoomRsp`/`ModeInfo` **均不下发**，登记 **S-12** | **`RoomPage` 顶部 `RoomInfoBar`（含「用将 / 用牌」徽标段，点击开只读 `PackPanel`）+ 模式大厅右上「将池」** | **6.3.1 / 4.5.3 B** | ✅ 包清单先用本地规则镜像降级并明确标注，S-12 后只换绑定 |
| 14 | 配置变更回执 | `roomConfigUpdated` | 信息条即时刷新 + 非房主只读 | **6.3.1** | ⚠️→✅ |
| 15 | 旁观 | `sanguosha_rooms.json` 标 `allow_spectate.user_editable=true`，`0x1046` 房主可改且 `ConfigChanged` 回执生效；但插件**无旁观席位 / 旁观加入链路**（框架 `JoinRoom` 只入座、`RoomListResponse` 无旁观字段、插件无 spectator 通道），登记服务端待补 **S-11** | 房间行「旁观」**禁用态** + 说明 Toast；房主配置面板「允许旁观」开关**置为可改**，并注明「仅改配置，旁观入口待服务端补齐」 | 4.5.3 B / 6.3.1 / V6-11 | ✅ 不做假入口 |
| 16 | 调试消息组 | `0x104A` `debugEndGame()`、`0x1206` `requestSnapshot()`、`0x120A` `requestDebugHero()`、`0x120C` `requestDebugSeed()`、`0x14FF` `devPing()`（均仅 `debug_tools=true` 注册） | **不进正式 UI**，五条统一由 `debug_tools` 调试面板承载；V9-1 借 `0x120A` 指定武将触发全 AskType | 13 章 / 9.5 | ✅ 明确登记 |
| 17 | PVE 创建 / 离开 / 事件 | `0x1050` / `0x1052` / `0x104C` | PVE「开始对战」按钮（大厅人机页签，7.1.1） | 7.1 | ✅ |
| 18 | 竞技场 | `0x108x`（服务端未注册） | 大厅「竞技场」页签 → **`ArenaSoonPanel` 漂亮占位画面**（7.2，与 `MatchPage` `comingSoon` 同源） | 7.2 | ✅ 计划延后，不实现匹配交互 |
| 19 | 公告 / 横幅 / 排行 / 昵称资料 / 版本 | `0x1020/1022` `0x1023` `0x1060/1062` `0x1000/1002/1004` `0x1008` | 公告页 / 顶部滚动横幅（服务端定时推送） / 排行页 / 个人中心 / 连接后自动 | 5.2 / 5.3 / 5.4 / 6.4 | ✅ |

服务端全部已实现能力均有 UI 入口；补齐 **#4 加密房密码透传（C-07）与建房参数进房后落地（C-11 / S-13）、#5 加密房加入密码弹窗、#6 快速加入 category 语义与「无房不自动建房」（C-08）、#12 的防占座单步直出、倒计时广播达标（D-02 / S-14 / C-12）与同 IP 逐座位降级（C-09）、#13 房间基本信息条与用将 / 用牌徽标（S-12）、#14 配置回执刷新、#15 旁观事实校正**；点将禁将 / 武将包 / 卡牌包 / 等级 / 积分 / 防作弊 / VIP **由服务端管理员在 `sanguosha_rooms.json` 统一设定**，普通场**永久不提供用户入口**（S-15 只在服务端执行、不增控件；6.1.0 / 6.2），人机对战的用户入口另见 7.1.2；#15/#16/#18 为「有能力但不做假入口」的明确登记，不是遗漏。★**人机对战不需要任何房间类入口**（7.1）；官方大厅的公会筛选 / 频道玩家列表 / 商城 / 卡牌阅览 / 战功等运营位，主框架无原生业务模块、插件需新增完整业务链路（非补字段级），本期一律不做点不动的假入口。

### 6.2 建房（F-09）—— 身份局普通场

**本节只适用 `identity_normal`**。人机对战的参数入口见 **7.1**，场次级白名单见 **6.1.0**。

**官方标准参数对照**：游卡十周年建房面板含房间名 / 人数 / 密码 / 出牌时间 / 允许聊天 / 允许旁观 / 点将禁将 / 等级限制 / 防作弊。★判定「本项目支不支持」一律以**服务端主框架接口与 proto 字段**为准（1.3.1 第 2 条）；主框架已冻结，下表「插件可补」项全部只改插件层、**零框架改动**。

| 参数 | 官方 | 主框架能力（冻结） | 本工程现状 | 落地路径 / 权威 | 约束 |
|---|---|---|---|---|---|
| 房间名 `label` | ✅ | `CreateRoomRequest{6=label}`，≤256B，`key=val` 格式 | ✅ 即时生效 | `CreateRoomRequest` = `"<自定义名>;mode=<mode_id>"` | 列表显示时解析掉 `;mode=`，不透出内部子串 |
| 人数 `maxPlayers` | ✅ | `CreateRoomRequest{2=max_players}` + 框架钳制 `[2,8]`；`getRoomMetadata()` 可读 | ✅ 即时生效（插件 `onRoomCreated` 以钳制值写 `rc->cfg_.seat_count`） | 6.2 cfg 契约表 | 由 `modeInfo.min_seats/max_seats`（3–8）驱动，禁止硬编码；进房后为**系统锁定项**，`0x1046` 改回 `10001` |
| 模式 `mode_id` | ✅ | `CreateRoomRequest{5=metadata}` ≤4096B | ✅ | `metadata.mode_id` + `label` 的 `mode=` 双写；`onBeforeRoomCreate` 校验 | `0x1040` 数据驱动 |
| 密码 `encrypted` / `password` | ✅ | `CreateRoomRequest{3,4}`，密码 ≤32B | ✅ 已落地（**C-07**，密码框可用） | 6.2 cfg 契约表 | 密码只进本次请求与内存，不进 `label` / `metadata` / qrc / 日志 / 房间列表文案 |
| **出牌时长 `play_time_sec`** | ✅ | `metadata` 扩展键 + `0x1046` 改配置 | ✅ 进房后落地（**C-11**；**S-13** 后一次生效） | 6.2 / 6.3.2 | 范围 `15–90`（`sanguosha_rooms.json`）；★这是**房间展示参数**，引擎 Ask 超时由 `ask_time_ms` 系列独立配置驱动（`session.cpp:597`），二者不等价，禁止互相冒充（V8-44） |
| **允许聊天 `allow_chat`** | ✅ | 同上 | ✅ 进房后落地（**C-11 / S-13**） | 6.2 / 5.5.3 | `user_editable:true`，默认 `true`；`false` 时房间聊天输入行隐藏 |
| 允许旁观 `allow_spectate` | ✅ | 同上 | ✅ 仅改配置 | 6.2 / 14.7 S-11 | `user_editable:true`，默认 `false`；配置可改**不代表旁观可用**，旁观席位链路待 **S-11** |
| 点将 / 禁将 / 武将包 / 卡牌包 | ✅ | **管道具备**：`metadata` 4096B 可带 `hero_packs[]` / `card_packs[]` / `banned_heroes[]`，插件 `setup_hero_selection()` / `build_deck()` 按此过滤；框架 `RoomListResponse` 无原生字段 | ✅ **服务端统一分配**：`sanguosha_rooms.json` 的 `hero_packs=["standard"]`、`card_packs=["standard","standard_ex"]` 由**管理员**维护；**普通场永久不提供用户选择入口** | 只读「将池」`PackPanel`（6.3.1 / S-12 / C-10）；**S-15** 只做服务端配置读取与执行、**不增任何控件** | 不做假入口；只读展示无勾选 / 开关 / 编辑，标注「由服务器统一设置」 |
| 等级 / 积分限制 | ✅ | **管道具备**：`getScore(name,playerId,out)` / `getScoresBatch`（`IGalaxyService.h:106/111`）+ `getPlayerProfile().metadata` + `on_before_player_enter_room`（global strand 同步、`return 0` 拒绝）+ `metadata.min_score` 自定义键 | ⚠️ **由服务器控制**：`sanguosha_rooms.json` 当前无积分 / 等级配置键，插件入房钩子当前只校验 PVE 占用 / 对局中 / 抓取真实 IP；**S-15** 增补配置键与钩子校验（插件层） | **S-15 / S-17** 补配置键与钩子；**UI 任何场次无任何入口** | ★**积分任何场次都不暴露给用户修改**（6.1.0 红线 1）；拒绝入房给中文原因；钩子在 global strand，禁止读 `room_table()`，只能读 `getRoomMetadata()` 镜像 |
| 防作弊（同 IP 等） | ✅ | **已部分具备**：`getPlayerIp`（`IGalaxyService.h:131`，global strand only）+ 插件 `on_before_player_enter_room` 暂存真实 IP + `SameIpMark`(evt=6) 房间级提示 + 框架 `fled` 逃跑标记 | ⚠️ 当前只提示、不阻断 | 房间级提示条 + **C-09** 逐座位角标；升级为「同 IP 禁止入房」属 **S-15** 插件补充 | 不编造服务端未下发的 IP 清单；**不提供用户开关** |
| VIP / 加密以外的高级房 | ✅ | **管道具备**：`metadata` 自定义键 + 入房钩子校验；框架无 VIP 原生概念 | ⚠️ 未实现 | 本期不做入口；登记 **S-15** | 不做假入口 |

★**主框架能力红线**：上表 ⚠️ 项**不是「服务端无能力」**，而是「框架原语齐备、插件当前未实现」。补齐路径统一为 `CreateRoomRequest.metadata` / `label` 扩展键 + `on_before_player_enter_room` 钩子 + `getScore` / `getPlayerIp` / `getPlayerProfile` 既有查询接口 + 选将期候选池过滤，**服务端主框架 `src/**`、`sdk/sdk-cpp/**`、`cmake/**` 零修改**；扩展键须在 6.2 与 `sanguosha_rooms.json` 同步文档化并版本化，`metadata` ≤4096B、`label` ≤256B。★**普通场的用户入口只限下表 6 项，S-15 落地也不得增控件**；人机对战的用户入口另见 7.1，两者按 `mode_id` 隔离。

**★普通场用户可设参数白名单（评审口径）**

| # | 参数 | 控件 | 默认值来源 | 落地 |
|---|---|---|---|---|
| 1 | 房间名 | 文本输入（自动补 `;mode=`） | 上次使用值 / 默认名 | `CreateRoomRequest.label` |
| 2 | 人数 | 下拉（3–8） | `modeInfo.min_seats/max_seats` | `CreateRoomRequest.max_players` |
| 3 | 出牌时长 | 下拉（15–90） | `play_time_sec.default` | C-11 → `0x1046`（S-13 后一次生效） |
| 4 | 允许聊天 | 开关 | `allow_chat.default=true` | 同上 |
| 5 | 允许旁观 | 开关 | `allow_spectate.default=false` | 同上（仅改配置，S-11） |
| 6 | 加密房 + 密码 | 开关 + 密码输入（≤32B） | 默认不加密 | C-07 → `CreateRoomRequest{3,4}` |

**不出现在对话框内**：点将、禁将、武将包、卡牌包、等级、积分、准入条件、同 IP 处置、VIP / 高级房、AI 难度、身份配比。只读「将池」`PackPanel` 与右栏 `packCard` 的「用将 · 用牌」段属**结果展示**，不是选择入口。

`createRoom(cfg)` 的 cfg 字段契约：

| 键 | 值 | 说明 |
|---|---|---|
| `category` | `"sanguosha_identity"`（固定） | 框架 `onBeforeRoomCreate` 以此识别 |
| `maxPlayers` | `seat_count`（3–8） | 填错会导致 `is_full()` 判断错误 → `startGame` 回 `2015` |
| `label` | `"<自定义名>;mode=<mode_id>"` | 必须保留 `;mode=` 子串 |
| `metadata` | `{mode_id, seat_count, play_time_sec}` | `makeRoomMetadata()` 三键，≤4KB；`play_time_sec` 建房时不生效（见上表） |
| `encrypted` / `password` | `true` / 1–32 字节 | **C-07 已落地**：`createRoom(cfg)` 透传 `CreateRoomRequest{3,4}`；空串 = 无密码 |
| `play_time_sec` / `allow_chat` / `allow_spectate` | 建房面板取值 | **仅作为 C-11 的暂存参数**，不直接决定房间配置 |

`CreateRoomDialog` 控件清单（金框 `GiltFrame` + `PlaqueTitle`「建立房间」）：自定义房名（自动补 `;mode=<mode_id>`）、人数下拉、出牌时长下拉、允许聊天开关、允许旁观开关（仅改配置，见 S-11）、**加密开关 + 密码输入**（`echoPassword`，≤32 字节，非空校验）、确定 / 取消（`GiltButton`）；**仅此 6 类**。出牌时长与两项开关下方小字标注「进房后生效」。★**对话框几何（2026-11-12 实测修正）**：`PlaqueTitle` 锚顶、确定 / 取消恒锚框底（`btnRow`），中间的 `Flickable` 吃剩余高度；内容超高**只在中间区域滚动**，底部按钮永不滚出视野。`Column` 宽度必须预留 `scrollBarW` 专用 gutter，`SgsScrollBar` 锚 `body.right` 且只占该槽位——旧版内容宽 = 全框宽，滚动条压在输入框右端与三枚开关上；且框高用 `gapXl`、内容高用 `gapLg` 两套内边距，内容明明放得下也恒多 6px 让滚动条常显。★对话框内**不含**点将 / 禁将 / 武将包 / 卡牌包 / 等级 / 积分 / 防作弊 / VIP 任何控件（含禁用态），避免假入口。

★**C-11（客户端契约补齐，第 6 章必做，零协议改动）**：`createRoom(cfg)` 须把 `play_time_sec` / `allow_chat` / `allow_spectate` 三项暂存到**独立的建房待落地成员**（`createRoomFinished` 会清空 `pendingCreateCfg_`，不得依赖它）；建房成功以 `roomStateChanged()` + `inRoom()==true` 判定（不依赖 `isOwner()` 时序）；确认 `isOwner` 后**立即补发一次** `updateRoomConfig({play_time_sec, allow_chat, allow_spectate})` —— 数值字段传选定值、三态字段显式传 `0`/`1`（`-1` 才是不改）、`seat_count` 传 `0`（不改，避免 `10001`）。`roomConfigUpdated` 成功 + `ConfigChanged`（0x1048 evt=7）+ `queryRoom()` 回包后，以**服务端真实值**刷新 `RoomInfoBar` 与配置面板；失败按 `10001`/`10002` 给中文提示并保留默认值。**禁止**用客户端乐观值冒充已生效。`MockGameClient` 同步该补发行为。

★**S-13（插件侧待补，零协议改动）**：`onRoomCreated` 解析 `metadata` 的 `play_time_sec`（并按 `validate_config()` 校验 15–90 边界）、以及新增的 `allow_chat` / `allow_spectate` 键写入 `rc->cfg_`，使建房参数一次生效。S-13 到位后 **C-11 的补发停用**（避免重复写配置），对话框与页面结构零改动；S-13 未到位时 C-11 是唯一落地路径。

- 人数与出牌时长下拉项必须**数据驱动**：**人数**取 `modeInfo` 的 `min_seats/max_seats`（取不到回落 `mode_ui.json.seatMin/seatMax`）；**时长**取本地 `mode_ui.json` 的 `timeMin/timeMax`（★2026-11-14 修正：协议 `GameConfigBrief` 不下发 `play_time_min/max`，原表述「配置的 `play_time_sec{min,max}`」无对应字段）。**禁止硬编码 3–8 / 15–90**（改 `mode_ui.json` 按总体方案书 2.6.1 阶段五重新安装即生效，见 V7-10）。
- 建房成功后：`roomStateChanged()` + `inRoom()==true` → 进 `RoomPage`；C-11 的补发与 `queryRoom()` 并行，二者都完成前配置段显加载态，不闪默认值。


### 6.3 房间内（F-11、F-14…F-19）

- **座位表**（F-14）：`players` 模型字段见 `player_list_model.h`（`seat/playerId/nickname/heroId/heroName/kingdom/kingdomName/hp/maxHp/handCount/role/roleName/roleRevealed/alive/fled/trustee/online/chained/flipped/equips/isSelf/isOwner/isLord/ready/armor/isAi`）+ 基线已落地 `judgeArea`/`equipSlots`（2.7 A 表 G-05/G-06）。
  - 座位槽位数量按 `max_players`/`seat_count` 渲染，**空位显"空座"占位**（避免人数变化导致布局跳动）。
- **准备**（F-15）：`setReady(true/false)` + `allReady` 指示。框架 `endGame` 后自动重置就绪态，**直接 `setReady(true)` 即可**（无需先取消）。
- **改配置**（F-16）：`updateRoomConfig(patch)`（0x1046）→ `roomConfigUpdated`。数值字段 `0`=不改、三态字段 `-1`=不改。系统锁定键改之回 `10001`，越界回 `10002`（附 min/max）→ UI 必须显示具体越界范围。★2026-11-16 用户红线：**房间参数创建后只读不可再改**——本 API 仅作为 S-13 建房参数落地的兼容补发通道（`maybeApplyCreateConfig` 比对服务端真实值后按需补发），**UI 不再暴露任何编辑控件**；服务端不得锁死该消息（它是建房参数落地兼容通道）。
- **踢人**（F-17）：`kickPlayer(seat)`（0x104E）→ `playerKicked`；禁踢自己回 `CannotKickSelf(2016)`，UI 隐藏自己的踢人按钮。
- **开局**（F-18）：`startGame()`（0x1044）。失败分支：不满员 `2015`、终检失败 `10020`（身份配比缺失/卡包武将包无效）。
- **房间事件提示**（F-19）：`roomEvent(evt)` 覆盖 `0x1048` **全集 11 类** —— `PlayerJoin=1/PlayerLeave=2/PlayerReady=3/PlayerKicked=4/OwnerChanged=5/SameIpMark=6/ConfigChanged=7/AskLeave=8/KickSuggest=9/RoomDismiss=10/RoomTimer=11`；`ownerChanged(seat,isSelf)`、`roomDismissed()` → Toast/提示条。
- ★**防占位单步直出**（2026-11-16 用户红线修订，替代三段式；服务端 `plugin_main.cpp::step_degrade()` → `push_anti_squat()`；客户端 `onRoomEventPush` 只对 1/2/3/4/5/6/7/10 改状态，**8/9 由 `roomEvent(int)` 信号原样透出**，QML 直接监听即可，零 `GameClient` 契约改动）：
  > 用户原话：「倒计时满后踢出房间，应该直接踢出，然后给个提示就行，怎么还要弹出对话框，再给用户操作时间？」——**倒计时归零 → 一步直接移出 + 提示，不弹对话框、不给操作时间**。

  | evt | 推送对象 | UI 行为 |
  |---|---|---|
  | `AskLeave=8`（`auto=true` 恒真） | 被判定占座的目标玩家（在线） | **恒自动** `leaveRoom()` + Toast「长时间未准备，已自动离开房间」；**不弹确认框、不显提示条**（`GameClient` case8 无条件自离，RoomPage `onAskLeaveReceived` 只提示） |
  | `KickSuggest=9`（`auto=true`） | 房主（当目标**掉线**时） | 房主客户端**幂等自动回 0x104E** 代踢（`autoKickHandledSeats_` 去重，只踢一次）；掉线者收不到推送且 ticker 踢不了（`kickPlayerFromRoom` 取 `currentCallerPlayerId()`，定时器上下文必非房主 → 静默失败），经房主客户端代踢是唯一可靠的服务端移出路径 |
  | `KickSuggest=9`（`auto=false`） | 房主 | 兜底形态：提示条 + `kickPlayer(seat)` 快捷按钮（手动处置） |
  | `RoomDismiss=10` | 房间全体 + **最后离房者点对点补发** | `roomDismissed()` → 清房间态 → 回 `ModeLobbyPage` + Toast「房间已解散」；PVE 不监听该信号（7.1）。★空房解散时广播列表已无离房者，`on_player_leave_room` 必须**点对点补发**该事件（2026-11-16 盲区修复），否则「离开后有时不提示房间解散」 |

  ★`AntiSquatEvt{seat, player_id, stage, auto_action}` 的 `stage=1/2` 分别对应 8/9；服务端 `degrade_final_pushed_` 节流（每次入座只推一次，离座/就绪/重连/掉线复位），`degrade_stage_=3` 为终态标记。房主本人掉线/缺位时退回 AskLeave 直推，真正移出由框架 `prepare_timeout`（5 分钟）兜底。**房间恒保持 PREPARING 不主动 `dismissRoom`**（插件主动解散次数 = 0）。★该事件**不含任何时长字段**，服务端 deadline 全是内部量（6.3.2），达标态精确倒计时由 **S-14 / C-12** 的 `RoomTimerPush` 承载。
- **用将 / 用牌**（房间页右栏徽标 + 模式大厅「将池」）：只读展示当前模式支持的武将包与卡牌包，数据源与降级口径见 6.3.1；★**普通场由服务器统一分配，管理员在 `sanguosha_rooms.json` 设定**，永久不提供点将 / 禁将 / 选包编辑入口（6.1.0 / 6.2）；人机对战的用户设置入口另见 7.1.2。
- **房间聊天**（4.5.4 右栏下段）：单框 + `[房间 / 世界]` tab，频道串与只读规则按 5.5.3；`allow_chat=false` 隐藏输入行、列表只读。
- **同 IP**：基线 `onRoomEventPush` case 1/6 只置 `roomInfo.is_same_ip=true`（房间级 bool），**未把 `same_ip_with[]` 解到座位**；按 **C-09（P0，第 6 章必做）** 在 `players` 增 `sameIpWith` 后，**达标态**在玩家图片（头像区）之上叠朱砂「同 IP」条，**临时降级**（并行开发期）只显房间级提示条；不得以降级态交付。
- **踢人位置**：统一在**非己座位卡右上**（房主可见），底部操作条不放踢人（4.5.4 与 F-17 同源）。
- **离开**（F-11）：`leaveRoom()`。★对局中调用会被判逃跑（8.10），UI 必须二次确认并明确提示"离开将判逃跑"。

#### 6.3.1 房间身份并入窄标题栏（★#12/#13/#14 的落位；2026-11-15 两轮定稿 → **2026-11-16 第三轮定稿，本节为准**）

**★形态定稿（2026-11-16）**：`RoomPage` 顶部**不再有独立信息行**。旧版 `panels/TopBar.qml`（玩家信息居左 + 录像 / 公告 / 排行 / 设置 / 返回 5 枚按钮居右）与其下那条 `RoomInfoBar`（高 `infoH = clamp(round(0.055·H), 34, 44)`）**全部删除**；顶部为与大厅 `SgsTitleBar` **同构、同功能**的窄标题栏 `panels/RoomTitleBar.qml`（同一 `Layout.titleBarH` = `clamp(round(0.042·H), 26, 34)`、同一 `bgBase2` 底 + 1dp `goldDim` 底边）：**左侧 = 公告滚动横幅 `SgsMarqueeBar`（compact/flat）**，**右侧 = 「设置」`GiltIconButton` + 「返回」`GiltButton`**。设备像素几何：1280×800 下标题栏高 34，右侧按钮高 26（与大厅图标按钮同尺寸）。★**房间信息全部落在右栏只读「房间信息」卡**（用户原话「房间信息全部应该落在右侧房间信息框里显示，房间信息为只读」）。

**★信息唯一来源纪律（2026-11-16 更新）**：

| 信息 | **唯一落点** | 明令不得再出现于此 |
|---|---|---|
| 房名（去 `;mode=` 子串）/ 房号（可点复制）/ 模式·人数 / 房主金「主」徽+昵称 / 状态 / 座位 N（锁定）·出牌时长 / 聊天·旁观允许态 / 用将 / 用牌（含数据来源标注） | **右栏只读「房间信息」`infoCard`**（含用将用牌，2026-11-16 并入） | 标题栏（只留公告横幅）、底部操作条、任何独立 packCard / PackPanel |
| 房间参数（出牌时长 / 聊天 / 旁观 / 座位数） | **建房时设定，创建后只读**——唯一落点即上行 `infoCard` 的只读显示 | 任何编辑控件（cbPlayTime / chkChat / chkSpec / SgsComboBox）、「应用配置」按钮、`updateRoomConfig` 调用 |
| 房间设置（导航） | **标题栏「设置」图标 = 真实导航** `AppUi.openSubPage(Route.PAGES.settings)`（与大厅同落点） | 齿轮闪配置卡假入口（`showSettings` / `cfgFlash` / `locateConfigPanel` 已删净） |
| 离开房间 | **标题栏右侧唯一一枚带文字的「返回」按钮**（语义 = 回前一页面） | 底部操作条左端、home 图标（图标语义归大厅）、任何第二处离开入口 |

**`RoomTitleBar` 构成（2026-11-16）**：

| 段 | 内容 | 数据源 | 样式 |
|---|---|---|---|
| 左侧横幅 | 与大厅同款 `SgsMarqueeBar`（compact + flat，无边框） | `gameClient.bannerText`（与大厅同一数据源，**只认 0x1023 定时推送**，不是公告列表） | 点击打开公告子页（`openSubPage(announce)`）；满 `bannerRepeat` 轮后收起、区域留空；无推送不显示、不占位 |
| 「设置」图标 | `GiltIconButton{iconId:"settings"}`（与「返回」图标同列，带 `Accessible.name`） | `settingsClicked()` → `AppUi.openSubPage(Route.PAGES.settings)` | 真实导航动作（非假入口）；hover 禁上浮 + 文字提示（★#190） |
| 「返回」按钮 | ★#190（2026-11-16 第五轮，凌驾红线②在菜单栏的形态）：`GiltIconButton{iconId:"back"}` 纯图标，`text:"返回（离开房间）"` 只作 hover 提示与无障碍名 | `backRequested()` → `RoomPage.requestLeave()` → 等待房直接 `leaveRoom()`、对局中二次确认判逃跑 | ★**与大厅 home 图标双重区分**：home = 绝对「回首页」（全客户端唯一，只在 `SgsTitleBar`）；「返回」= 相对「回前一页面」（离房后 route.js 的 `inRoom` 退位自然回落模式大厅）。菜单栏按钮一律纯图标，语义由 hover 文字提示传达 |

**★按钮语义唯一性（2026-11-15 第三轮实测 → 2026-11-16 终稿）**

| # | 历史形态 | 实测问题 | 终稿 |
|---|---|---|---|
| 6 | 标题栏 `home` 图标执行 `leaveRoom()` → 回**模式大厅** | 大厅 `SgsTitleBar` 的**同一个 `home` 图标**执行「**返回首页**」；同一图标两种落点，且房间页图标无文字，退出动作不自解释 | **`home` 图标全客户端唯一语义 = 返回首页**，只出现在 `SgsTitleBar`；房间页不得出现该图标。离开用 `back` 图标（★#190 第五轮：菜单栏纯图标，凌驾红线②在菜单栏的形态），语义 = 回前一页面，hover 提示「返回（离开房间）」；与大厅 home 图标不同，不再可能混淆 |
| 7 | 标题栏 `settings` 齿轮（仅房主） | 点击只让右栏 `cfgCard` 边框闪 900ms + Toast；配置卡本就常驻 → **点了不产生任何状态变化**，属假入口 | **旧齿轮假入口删除**（`showSettings` / `settingsRequested` / `cfgFlash` / `locateConfigPanel()` / 定位 Toast 删净）。2026-11-16 起「设置」图标回归但**语义变了**：= 打开设置子页（真实导航，与大厅同一落点），房间配置本身只读、不再有可闪可定位的编辑卡 |
| 8 | 底部操作条左端「离开」文字按钮（更早一版） | 与标题栏「离开」重复；主操作被拆到两端 | 保持删除。**「返回」全页唯一离房入口**在标题栏右侧；底部条仍只有右端准备 / 开始 |

> 评审结论链：① 破坏性动作的自解释在**菜单栏形态**下由 hover 文字提示承担（★#190 第五轮定稿：菜单栏按钮一律纯图标，凌驾「必须可见文字」在菜单栏的形态；二次确认弹窗仍在）；②「返回」的定义是**返回前一页面**（用户 2026-11-16 原话），房间页前一页面恒为模式大厅，由路由退位自然回落，不在按钮里硬跳页；③ 与大厅 home（绝对回首页）在**图标**上区分（home 不进房间页），消除同图标两义。

**同 IP 标记**（不属标题栏）：**达标态**朱砂「同 IP」条叠在玩家图片（头像区）之上，与 `ReadySeal` 分居上下；**临时降级**只显房间级提示条。基线 `onRoomEventPush` case 1/6 只置 `roomInfo.is_same_ip=true`，逐座位渲染依赖 **C-09** 的 `players[].sameIpWith`；仅提示，不做任何限制或判断，不得以降级态交付。

**刷新纪律**：① `roomConfigUpdated` / `ConfigChanged`（0x1048 evt=7）到达后**立即重读 `roomInfo` 刷新右栏只读信息卡**，不等待下一次进房；② `OwnerChanged`（evt=5）→ 只更新房主段与「开始游戏」可见性；③ `SameIpMark`（evt=6）→ 只更新对应座位角标；④ 全部字段只读展示，**UI 不自行推导任何房间规则**（人数上限、是否可开局一律以服务端 `startGame` 回执为准）；⑤ `AskLeave`(8) / `KickSuggest`(9) 不改信息卡字段，只按 6.3 单步直出表处理（Toast / 自动代踢）；⑥ `RoomDismiss`(10) → 清房间态并随路由离开 `RoomPage`（含最后离房者点对点补发的那条）。

**★已删除的重复 / 不合理项（2026-11-15，逐条对照用户评审意见）**：

| # | 原形态 | 问题 | 处置 |
|---|---|---|---|
| 1 | 顶部 `TopBar`（个人中心卡 + 5 枚图标） | 与大厅窄标题栏完全不是一套；高度是窄标题栏的 ~2 倍 | 删除组件，换 `RoomTitleBar` |
| 2 | `RoomInfoBar` 独立一行 | 与右栏配置逐项重复（出牌时长 / 聊天 / 旁观），且白占 44dp 高度 | 删除整行（209 行 QML），身份信息并入标题栏 |
| 3 | 标题栏「聊天开」「旁观关」两枚**只读徽** | 点了没反应，却与右栏可改的 `chkChat` / `chkSpec` 表达同一状态 | 徽标删除；★2026-11-16 起 `chkChat`/`chkSpec` 开关本身也删除（创建后只读），聊天/旁观只在 `infoCard` 只读显示真实值 |
| 4 | 标题栏「用将用牌」徽 + 独立 `PackPanel` 弹层 | 与右栏 `packCard` 内容同源；徽标本身不可见文字（只能靠 hover） | 徽标删除；★2026-11-16 起 `packCard` 与 `PackPanel` 一并删除，用将用牌**并入只读 `infoCard`**（用户原话「用将用牌不要单独显示一个框，合并到房间信息中」） |
| 5 | 标题栏齿轮 与 底部操作条「离开」 分居两端 | 主操作被拆开，底部条左端孤零零一个按钮 | 底部条左端按钮删除、**主操作恒在右端**；上移到标题栏的齿轮随后在第三轮被判为假入口再删（见下方「按钮语义唯一性」#7），离开则改为唯一一枚带文字按钮（#6/#8），**本行最终形态以新表为准** |

#### 6.3.2 防占座倒计时广播与玩家信息（等待页）

**★主框架能力判定（唯一依据，框架冻结零修改）**：`IGalaxyService` 已提供 `broadcastRoom(roomId,data)` / `(roomId,exclude,data)` / `(roomId,playerIds,data)`（`IGalaxyService.h:55-57`；注释 `:53` 明确可在 global strand **或对应 room strand** 调用）、`broadcastGlobal`(:58)、`sendMessage`(:54)、`startTimer(roomId,ms,repeat)` / `cancelTimer`(:66-67)、`getRoomMetadata` / `setRoomMetadata`(:124/:88)。插件侧已封装 `deliver_public()`（`session.cpp:351-355`，内部即 `broadcastRoom`）、已有 **200ms 房间 ticker**（`plugin_main.cpp:2340-2341` `startTimer(roomId,kRoomTickMs,1)` → `room_on_tick()`）与 `make_push_frame` 自构 wire 帧红线（`session.cpp:6`）。**因此「某玩家不准备、其倒计时全场可见」完全在主框架现成能力范围内**：只须在 `room_on_tick()` 里按既有 deadline 算出剩余毫秒并 `deliver_public` 一条推送，**服务端主框架零修改**。

**D-02（服务端缺陷，官方标准必达，与 D-01 同级）**：游卡官方等待房中，未准备座位的倒计时与剩余秒数对所有在场玩家可见。当前插件 `room_on_tick` / `step_degrade` 虽已维护四个 deadline —— 入座未准备 `auto_kick_unready_sec=120`、段间宽限 `degrade_grace_sec=15`、房主不开始 `auto_kick_owner_sec=180`、PREPARING 掉线清座 `preparing_offline_kick_sec=120`（均取 `sanguosha_rooms.json`）—— 但 `PlayerJoinEvt` / `AntiSquatEvt` 不带时长、`roomEvent(int)` 只透 8/9 码值，**插件没有广播这条计时**。这是插件实现缺陷，不是框架能力限制；按 1.3.1 第 3 条登记 **D-02**，补丁落插件层，**交付前必须关闭（V14-7）**。

**S-14 补丁设计（P0 必做，零框架改动）**

| 项 | 定稿 |
|---|---|
| 推送 | 新增 `RoomTimerPush`（建议 `0x104D`；亦可复用 `kMsgRoomEventPush` 增 evt=11），由 `deliver_public()` **全体广播**。★实现口径：房间等待期无 `GameSession`，走等价路径 `push_room_event()` → `g_api_->broadcastRoom()`（`session.cpp::deliver_public` 内部即此调用），推送体仍用 `make_push_frame` 自构完整 wire 帧 |
| 触发 | `room_on_tick()` 每 200ms 巡检；**节流**：仅在 `kind`/`seat` 变化、剩余毫秒跨越 `1s` 边界、或条清零时推送，不每 tick 推 |
| 字段 | `room_id / seq / kind(unready / grace / owner / offline) / seat / player_id / remaining_ms / total_ms`；一律**相对剩余毫秒**，客户端本地 `QElapsedTimer` 单调钟倒数，不做跨进程时钟对齐 |
| strand | `room_on_tick` 在 room strand，`broadcastRoom` 允许该 strand（`IGalaxyService.h:53`）；推送体自构完整 wire 帧（`make_push_frame`，不依赖框架建帧） |
| 清除 | `setReady(true)` / `PlayerReady(3)` / `PlayerLeave(2)` / `RoomDismiss(10)` 时推 `remaining_ms=0` 清条 |
| 扩展 | 房主未开局与掉线宽限走同一条推送的 `kind=owner/offline`，不另开消息号 |

**C-12（客户端，纯解码）**：`modules/game` 解码 `RoomTimerPush` → `players[].prepareRemainingMs` / `roomTimer` 属性与信号，`MockGameClient` 同步；零协议改动。

**界面（达标态为默认目标）**

| 界面元素 | 位置 | 呈现 |
|---|---|---|
| `PrepareDeadlineBar` | 每个未准备座位卡底缘，高 `clamp(0.02·cardH, 3, 5)`dp | 随 `remaining_ms` 收缩、<25% 转朱砂、**显「N s」**；本地单调钟驱动，重连后由下一条推送校正 |
| `PendingReadyBanner`（红色提醒） | 底部条上方 / 座位区顶部，横跨座位区宽，高 `clamp(0.05·seatAreaH, 28, 40)`dp | 已入座 ≥2 且 `!allReady` 时常驻，尤其**仅剩 1 人未准备**时强制显；朱砂底 + 米黄书法字「尚有 N 人未准备 · **剩余 M 秒后将被请离房间**」+ 1dp `gold` 边 + 2 层半透明矩形慢速呼吸；`M` = 未准备座位 `prepareRemainingMs` 最小值；与 `allReady` 金色横幅**互斥**；归零后该座位清空、房间继续等待，房主被请离时 `OwnerChanged` 后即时切换金冠与按钮（S-19 达标态）；**不显「房间将解散」**；`reduceMotion` 直接终态 |
| `GraceBar` | `AskLeave` 模态 / `KickSuggest` 提示条 | 随 `grace_remaining_ms` 收缩并显秒数；归零触发对应动作 |
| 房主未开局提示 | `PendingReadyBanner` 下方一行小字（不与红色横幅重叠） | `kind=owner` 驱动，显「房主未开始，N 秒后自动处理」；归零后房主被请离、下一人自动接任房主（`OwnerChanged`），房间继续等待，不解散 |
| 掉线宽限 | 掉线座位卡 `StatusMarks` 旁 | `kind=offline` 驱动，显「重连中 N s」+ 朱砂描边（8.11 #42 同源）；**对局中同样生效**（见下方「★对局内掉线宽限」） |

**刷新纪律**：① `setReady(true)` 成功 / `PlayerReady(3)` / `PlayerLeave(2)` 即清对应座位条；② `ConfigChanged(7)` 不改倒计时；③ `RoomDismiss(10)` 清全部条并随路由离开；④ 所有条共享一个 `QElapsedTimer` 读数，不各自起 Timer；⑤ 广播丢失 / 断线重连窗口用最近一次 `remaining_ms` 与本地单调钟续算，收到 `remaining_ms=0` 或新推送即校正，**不编造秒数**；⑥ `reduceMotion` 时条仍随单调钟收缩（状态不是动效），入场动画跳过；⑦ **禁止**用 `roomInfo.play_time_sec` 充当任何倒计时（V8-44 同源红线）。

**界面分工**：`PrepareDeadlineBar` 管**逐座位**的条与秒数，`PendingReadyBanner` 管**房间级**的红色提醒与最短剩余，两者读同一条 `RoomTimerPush`、不重复起 Timer；`allReady` 后红色横幅立即隐去并切换金色全员就绪横幅。

**★对局内掉线宽限（2026-11-15 契约扩项④）**：`room_on_tick()` 的 `in_game_` 段此前**直接 `return`**，`kind="offline"` 只在 PREPARING 段推送 —— 对局里有人掉线时，客户端只看到一枚「离线」角标，看不到「还剩几秒可以重连」。现改为：对局中每拍由 **`GameSession::fill_flee_deadlines()`** 摊平会话侧权威的 `flee_deadline_ms`（只输出 `flee_deadline_ms != 0` 的真实玩家座位，AI 座位与已判逃跑座位不输出），复用**同一个** `emit_timer_kind(..., "offline", ...)`（节流键 `(kind,seat)` 与清零帧语义完全不变），`total_ms` 取 `flee_grace_ms()`。重连成功时（`on_room_signal` 的 `online:` 分支）补推一帧 `remaining_ms=0`，否则会话已清 deadline、再也不会为这个座位推送，客户端会永久停在一个旧秒数。

客户端侧：`PlayerListModel` 座位行除既有的 `remainingMs` / `totalMs` 外，新增 `timerKind`（原样透出服务端 `kind`，**不翻译**），`clearSeatTimers()` 一并清零；`SeatUnit.qml` 的 `offlineRemainingSec` 只在 `timerKind === "offline" && remainingMs > 0` 时显示「重连中 N s」，秒数仅做 `ceil` 换算（**QML 自己数秒=红线**）。★为什么要 `timerKind`：等待房同一时刻只有一个计时条，只读 `remainingMs` 会把「未准备 / 房主未开局」的秒数错贴到重连语义上。摆放位置：状态标记行（0.43–0.55H）与 `SeatTurnStrip`（0.72H）之间的空带 0.58–0.66H、横向 0.20–0.80W（左不压 `EquipMini` ≤0.22W，右不压技能 chips ≥0.78W）。

**达标态（第 6 章已切换）**：S-14 / D-02 的 `RoomTimerEvt` 广播与 S-19 / D-03 的归零请离已在第 6 章合流，客户端 `PrepareDeadlineBar` / `PendingReadyBanner` 直接读 `roomTimer` 属性显真实秒数，`AskLeave(auto=true)` 触发目标自动离场；并行开发期的本地配置镜像参考条（标「参考」、不显秒数、不自动离场）与 `AskLeave` / `KickSuggest` 静态文字已删除，页面 / 控件 / 几何零改动。证据见 V6-24 / V6-28 与 M6-7 / M6-8；V14-7 / V14-8 留第 14 章收口复核，不允许以降级态交付。

**★倒计时到期的官方处置（确认）**：8 人齐、仅剩 1 人未准备时倒计时启动；**倒计时归零即把该未准备玩家请离房间（踢掉），座位清空恢复为空位卡，其余已准备玩家留在房内、房间保持 PREPARING 继续等待补人**，不解散、不跳页。**未准备者就是房主时也照请离**：主框架会把房主自动转给剩余玩家中 `join_order` 最小者（最早入座），`OwnerChanged` 广播后新房主金冠 / 踢人入口 / 开始游戏按钮即时切换，房间继续等待。这是游卡十周年官方标准。

**★解散房间的唯一两种情形（官方标准，且完全由主框架自然触发，插件不得主动解散）**

| # | 情形 | 框架触发点 |
|---|---|---|
| 1 | **房间变空（0 人）** | `RoomEngine::leave_room` / `kick` / `on_prepare_grace_timer` 内 `now_empty → r->dissolve()`（`room_engine.cpp:441-444`、`:550-552`，`room.cpp:491-492`）；`on_room_destroyed()` 广播 `RoomDismiss(10)`，UI 回模式大厅 |
| 2 | **PREPARING 停留超时（含「仅剩 1 人长时间占位」）** | `Room::arm_prepare_timer()` / `on_prepare_timer()`（`room.cpp:364-379`、`:496-507`）按 `prepare_timeout_minutes`（5 分钟，从进入 PREPARING 起算）`dissolve()`；`RoomEngine::cleanup_expired_rooms()`（`:1165-1196`）为兜底巡检 |

★框架按「PREPARING 停留时长」而非「人数 == 1」判定，但仅剩 1 人时无法开局，必然在 5 分钟后由框架自然解散——正是「仅 1 人长时间占位自然解散房间」的效果。**除上述两种，任何未准备 / 掉线 / 房主不开始 / 防占座路径都不得解散房间**。

**★主框架能力核对（冻结，零修改；用户的标准全部在能力内）**

| 能力 | 源码 | 结论 |
|---|---|---|
| 玩家自己离场 → 房主自动转移 | `RoomEngine::leave_room()`（`room_engine.cpp:405-449`）：`remove_player` 后 `was_owner && !now_empty → r->transfer_ownership()`；`Room::transfer_ownership()`（`room.cpp:134-151`）按 `join_order` 最小者选新房主并 `fire_on_owner_changed()`；`now_empty → dissolve()` | ✅ **房主本人未准备也可「请离」**：让房主客户端调 `leaveRoom()` 即可，下一人自动成为房主 |
| 房主踢普通玩家 | `RoomEngine::kick()`（`room_engine.cpp:488-558`）：`remove_player` → `onPlayerLeave(kicked=true)` → `onPlayerKicked`；同样 `was_owner` 转移 / `now_empty` dissolve；`kickPlayerFromRoom`(`IGalaxyService.h:84`) 取 `currentCallerPlayerId()` 作踢人者（`galaxy_service.cpp:433-446`），要求 caller 是房主、仅 PREPARING、**不可自踢 2016**（`:498-500`） | ✅ 单人离场、房间继续；❌ ticker 上下文无合法 caller，直调必返 2007 且静默失败（`room_ctx.h:40-43`），故插件不能自己调、也不得改主框架 |
| PREPARING 掉线宽限 | `Room::on_prepare_grace_timer()`（`room.cpp:451-493`）：`prepare_disconnect_grace_sec`（行业 60s）到期自动移除离线座位 + `transfer_ownership()` + 空房 `dissolve()` | ✅ **离线房主也自动转移房主**，不需要插件解散 |
| 插件侧状态同步 | `on_before_player_leave_room()`（`plugin_main.cpp:2593-2627`）PREPARING 且 `kickedFlag=0` 直接放行；`on_player_leave_room()`（`:2635-2678`）清座位 / 全部 deadline / `degrade_stage_`（注释明写「收到①AskLeave 后主动离场（正是方案书期望的正常路径）」）；`on_room_owner_changed()`（`:2691-2710`）更新 `rc->owner_player_id_`、清 `owner_start_deadline_ms_`、推 `OwnerChanged(evt=7)` | ✅ 客户端 `leaveRoom()` 后插件与 UI 自动收敛，**无需新增协议字段** |

**当前插件源码与标准的差异（D-03）**：`step_degrade()`（`plugin_main.cpp:1479-1529`）三段式为 `AskLeave(8)` → `KickSuggest(9)` → **stage 2 无条件 `push_room_dismiss()` + `g_api_->dismissRoom()` 主动解散整个房间**（`:1520-1528`），这是插件内**唯一**主动调 `dismissRoom` 的位置（`:2449` 的 `on_room_destroyed` 只是框架已销毁后广播通知，不属主动解散）。`room_on_tick()` 的未准备分支（`:1557-1569`，`skip_kick_stage=false`）与房主不开始分支（`:1594-1601`，`skip_kick_stage=true`）**最终都落到这一段**，与「未准备者是否房主」无关——`skip_kick_stage` 只决定要不要跳过给房主的 `KickSuggest`。

★但要如实说明：**正常路径并不会走到解散**。UI 方案书 6.3 表已规定 `AskLeave(8)` → 客户端自动 `leaveRoom()`；`on_player_leave_room()` 随即清掉 `degrade_stage_` / 全部 deadline，流程在第①段就收敛、房间继续。D-03 只影响「目标不响应（离线 / 客户端缺实现）且房主也没踢成」的兜底——**这个兜底本身写错了，必须删掉**。

**S-19 补丁设计（P0，插件层，零框架改动；★2026-11-16 按用户红线改为单步直出，本表为准）**

| 项 | 定稿 |
|---|---|
| 核心改动 | **删除 `step_degrade()` stage 2 的 `push_room_dismiss()` + `g_api_->dismissRoom()` 主动解散分支**，并按用户红线**收拢单步直出**（签名去掉 `skip_kick_stage`）：倒计时归零 → 一步直接移出 + 提示，**不弹对话框、不给操作时间**、不设段间宽限（`degrade_deadline_ms_` 即时 erase）；`degrade_final_pushed_` 节流（每次入座只推一次，离座/就绪/重连/掉线复位）；`degrade_stage_[playerId] = 3` 为**终态标记**（清理工位仍按 key 清） |
| 主路径（目标在线） | 倒计时归零 → `RoomTimerPush(action=auto_kick, remaining_ms=0)` 全场广播 + `AskLeave(8, auto=true)` 点对点推给目标 → **目标客户端无条件自动 `leaveRoom()`**（C-14，恒自动不弹确认）+ Toast「长时间未准备，已自动离开房间」→ 框架移除座位；若目标是房主 → `transfer_ownership()` 自动选新房主 → `OwnerChanged(evt=7)` → UI 金冠 / 踢人 / 开始按钮即时切换 |
| 掉线目标 | `KickSuggest(9, auto=true, seat=目标座位)` 推给**房主** → 房主客户端幂等自动回 `0x104E` 代踢（`autoKickHandledSeats_` 去重）——掉线者收不到推送，且 `kickPlayerFromRoom` 在 ticker 上下文踢不了（取 `currentCallerPlayerId()` 必非房主 → 返 2007 静默失败），**经房主客户端代踢是唯一可靠的服务端移出路径** |
| 兜底（房主本人掉线/缺位） | 退回 `AskLeave(8, auto=true)` 直推占位，真正移出由框架 `prepare_timeout`（5 分钟）自然解散兜底；`KickSuggest(auto=false)` 形态保留（提示条 + 快捷按钮，房主手动处置） |
| 解散条件收敛 | 插件主动 `dismissRoom` 调用次数 = **0**；解散只由框架 `now_empty`（立即）或 `prepare_timeout_minutes`（5 分钟）自然触发，`on_room_destroyed` 广播 `RoomDismiss(10)`；★**空房解散盲区修复**（2026-11-16）：最后一人离房时广播列表已无离房者，`on_player_leave_room` 必须**点对点补发** `RoomDismiss`（`push_event_to_player`），否则「离开后有时不提示房间解散」 |
| 配置 / 协议 | 沿用 `auto_kick_unready_sec=120` / `auto_kick_owner_sec=180` / `preparing_offline_kick_sec=120`（`sanguosha_rooms.json`；`degrade_grace_sec` 随三段式废止不再消费）；只增自定义 `RoomTimerPush.action` 与 `AntiSquatEvt.auto` 位（MINOR）；**主框架 `src/**`、`sdk/sdk-cpp/**`、`cmake/**`、`proto/framework/*.proto` 零修改** |

**C-14（客户端，第 6 章）**：`modules/game` 解 `RoomTimerPush.action` / `AntiSquatEvt.auto`；主路径 `AskLeave(auto=true)` → **无条件自动 `leaveRoom()`**（2026-11-16 起不看 `autoAction` 真假、恒自动，不弹确认框）；`OwnerChanged(evt=7)` 到达后即时刷新房主金冠 / 非己座位踢人入口 / 底部「开始游戏」按钮归属；`KickSuggest` 两条分支都要实现——`auto=true` 时房主客户端自动回 `0x104E`（带幂等 `autoKickHandledSeats_`），`auto=false` 时只弹提示条与快捷按钮、由房主手动确认（兜底形态）；★房间页 `onAskLeaveReceived` 只 Toast 不弹框；`resetRoomState()` 一并清 `inGame_`/`mySeat_`（阵亡后离房不留幽灵对局页）；`MockGameClient` 同步；**零协议改动、主框架零修改**。

**界面文案与状态（达标态）**：`PendingReadyBanner` 显「剩余 M 秒后未准备玩家将被请离房间」；归零后该座位卡 240ms 反向清槽（剪影退回 `opacity 0.22`、实金框转虚线、清昵称 / 就绪行 / `ReadySeal` / 倒计时条），战报行「XXX 已被请离，等待新玩家加入」，**房间不跳页、其余座位不动、金色全员就绪横幅保留**；若被请离者是房主，同步推「XXX 已离场，N 号位接任房主」并即时切换金冠与按钮。**不显「房间将解散」**——只有框架自然 `dissolve()` 时 `on_room_destroyed` 广播 `RoomDismiss(10)`，UI 才回模式大厅并显示 Toast。

**玩家信息**：`PlayerInfoCard`（4.5.4）数据只取 `queryProfile(playerId)` → `profileReceived` 的 `player_id/nickname/score/stats/cooldown_end`；房间页与对局页座位卡共用该浮层组件，对局页另叠加 8.2.5 `HeroDetailCard` 的武将段（不与玩家资料混排）。查询失败或字段缺失不弹空白框、不编造等级 / 称号 / 胜率。


### 6.4 排行榜（F-13、F-46）

- `refreshLeaderboard(offset,count,name)`（0x1060）→ `leaderboardUpdated`（模型为切片后的 `top`）+ `leaderboardReceived`（完整 `board`：`etag/top/self/surrounding`）。
- 渲染：**一张整表**（表头 + 斑马纹密集行 + 前三名金 / 银 / 铜徽），自我名次**压成表头右上角一行小字**（`font.caption`、右对齐、`elide`）：
  - 在榜：`我的名次 · 第 N 名 · 积分 X`；不在榜：`我的名次 · 未上榜 · 积分 X`（服务端 `rank=0/score=0` 时如实显示，不做并列推导）。
  - 「附近名次」（自己 ±5）由同一行的小字开关翻转，点开才在右下角浮出小面板；收起时不占任何空间。
  - ★**禁止再出现底部「我的名次」大横条**（旧版占 1/3 屏高，用户评审「不需要这么大，就是几个小字放右上角」）；列表因此吃满整个金框（V6-7e）。
- ★**禁止渲染并列同名次**：框架为 ordinal ranking（同分按 playerId 升序占不同连续名次），`sgs_leaderboard.proto` 已明确。
- `leaderboardRefreshed`（0x1062）→ 提示"榜单已刷新"并可自动重拉。

### 6.5 验收步骤

| 编号 | 验收项 | 方法 | 通过判据 | 自动/人工 |
|---|---|---|---|---|
| V6-1 | 模式列表数据驱动 | 见本节 | 服务端改动 `sanguosha_rooms.json` 增加一个模式（或改 `min_seats/max_seats`），`ModeSelectPage` 大类大按钮 / `ModeLobbyPage` 页签与建房人数下拉随之变化，**UI 代码零改动** | 自动+人工 |
| V6-2 | 建房字段契约 | 见本节 | 抓包确认 `CreateRoomRequest` 的 `category` / `label` / `metadata` 符合 6.2 cfg 契约表；`metadata` 含 `mode_id/seat_count/play_time_sec` 三键且 ≤4KB；`label` 含 `;mode=` 子串 | 自动+人工 |
| V6-3 | 8 人建房→准备→开局 | 见本节 | 8 个 GUI 客户端（或 1 GUI + 7 无头）完成建房/加入/准备/开局，房主开局按钮状态随 `allReady` 正确 | 自动+人工 |
| V6-4 | 房主功能 | 见本节 | 改配置（成功/系统锁定 `10001`/越界 `10002` 三种）、踢人（成功 + 踢自己 `2016`）、开局（成功 + 不满员 `2015`）全部按预期提示 | 自动+人工 |
| V6-5 | 房间事件（11 类全集） | 见本节 | 加入 / 离开 / 准备 / 被踢 / 房主转移 / 同 IP / 配置变更 / `AskLeave` / `KickSuggest` / `RoomDismiss` / `RoomTimer` 十一类均有正确提示；房主转移后 UI 房主标记同步；`AskLeave` 触发自动离场、`KickSuggest` 提供踢人快捷入口、`RoomDismiss` 回模式大厅、`RoomTimer` 双端同步倒计时 | 自动+人工 |
| V6-6 | 离开确认 | 见本节 | 对局中点击离开弹出逃跑警告；房间中离开正常 | 自动+人工 |
| V6-7 | 排行榜 | 见本节 | Top100 + 自己 + ±5 三块正确；人为造同分账号，名次连续不并列 | 自动+人工 |
| V6-8 | 座位表完备 | 见本节 | 一局中随机抽查，座位行的 `hp/maxHp/heroName/kingdomName/equipSlots/judgeArea/状态位` 与服务端 `PlayerPublicInfo` 一致 | 自动+人工 |
| V6-9 | 座位随事件刷新 | 见本节 | 一次伤害后 1 秒内座位表血量更新（G-04 修复生效） | 自动+人工 |
| V6-10 | 两级页面数据拉取 | 抓包走一遍 首页→模式大厅→返回首页→再进 | 模式列表只在进首页时拉一次；房间列表只在进模式大厅时拉一次；返回首页不产生周期性请求 | 自动+人工 |
| V6-11 | 房间名不透出内部子串 | 抽查 `label` 带 `;mode=` 的房间 | 浮层只显示自定义房名；「旁观」为禁用态；选中行金描边；状态字为朱砂色 | 人工 |
| V6-12 | **首页入口按钮对标** | 逐项核对 6.1.1 布局公式与状态矩阵（四档窗口） | 画面中央大类大按钮（金框 + 书法大类名 + 场次小字）+ 右侧竖排 **4 枚**玉牌功能列（对局录像 / 公告 / 排行榜 / 设置，**无音量、无退出登录**）+ 顶部公告横幅（无红印章，**与玩家资料卡同一行居顶、无外框、首帧即有正文**）+ 左上个人中心卡（**无账号 ID / 服务器 / 退出登录**）；hover/按下/选中/禁用四态正确、按下不缩尺寸、**所有按钮（含次按钮）hover 有可见反馈**、图标按钮 hover 只上浮不挂文字气泡；1024×640 下玉牌副标题走省略号不切半字；`0x1040` 增减模式时按钮 / 页签数量自动变化 | 自动+人工 |
| V6-13 | **房间基本信息条** | 建房 / 进房 / 房主转移 / 同 IP / 关聊天五种场景 | 房名（无 `;mode=`）、房号、模式、人数、出牌时长、房主金徽、状态、聊天/旁观允许态、同 IP 角标全部与 `roomInfo` 一致（**全部落在右栏只读「房间信息」卡**，标题栏只留公告横幅）；`roomConfigUpdated` 后 1 秒内刷新；★**房间参数创建后只读**：无任何编辑控件、无「应用配置」、无独立「房间设置」假入口（2026-11-16）；标题栏右侧 = 「设置」图标（真实导航设置子页）+「返回」文字按钮，无 `home` 图标、无第二处离开入口 | 自动+人工 |
| V6-14 | **服务端能力全覆盖** | 按 6.1.2 表逐项点一遍，并以插件 `kHandlerTable` / `RoomEventCode` / `PveEventCode` 反查 | 19 项均有对应 UI 入口或明确的「不做假入口」登记；`0x1048` 11 类事件（含 8/9 防占座、11 房间倒计时）、5 条 `debug_tools` 消息、20 条 handler 全部落位；无点不动的按钮、无缺失展示字段 | 人工 |
| V6-15 | **PVE 开始入口** | 从大厅「人机对战」页签点「开始对战」，经匹配动画进入对局页面 | 点「开始对战」直接 `createPveSessionWithConfig`；全程无建房 / 加入 / 准备 / 房主 / 房间号 UI；人数与时长取本地默认值，「对战设置」可改 | 自动+人工 |
| V6-16 | **加密房完整链路（C-07）** | 房主勾「设为加密房」填密码建房 → 另一客户端在房间行单击加入 → 分别输正确 / 错误 / 超 32 字节密码 | 抓包确认 `CreateRoomRequest` 带 `encrypted=true` 与 `password`，`roomList` 该行 `encrypted=true` 且显锁徽；正确密码入房、`WrongPassword` / `PasswordTooLong` 给中文提示且不跳页；密码不出现在 `label` / `metadata` / 日志 / 房间列表文案；`MockGameClient` 行为一致 | 自动+人工 |
| V6-17 | **房间行状态与禁用规则** | 构造 `state=0/1`、`locked=true`、`encrypted=true` 四类房间 | 「等待中」朱砂字；`state=1` 显「游戏中」、`locked=true` 显「已锁定」且两者「加入」`disabled`；加密行显金锁徽并弹密码框；★「旁观」入口**仅当该房 `allow_spectate=true` 时显示**（显示时为禁用态并给说明），`false` 或字段缺失时**不显示**（第 13 章 EXP-07）；选中行 2dp 金描边 | 自动+人工 |
| V6-18 | **快速加入 category（C-08）** | 大厅同时存在非加密 PREPARING 房、加密房、PLAYING 房，点「快速加入」并抓包 | 请求体 `category="sanguosha_identity"`（**不是 label、不是空串**）；只加入非满 / 非加密 / 未锁 / PREPARING 房；无可加入房时给中文提示且不卡大厅 | 自动+人工 |
| V6-19 | **用将 / 用牌只读卡与 S-12 换绑定** | 核对右栏 `packCard` 与 `PackPanel`；再让服务端在 `0x1042` 增 `hero_packs[]/card_packs[]`（Mock 等价假字段） | S-12 前显「标准武将 · 标准牌 + 标准EX」并带「本地规则基线」标注，与 `sgs_core/data` 的 `pack` 一致；S-12 / C-10 后只换绑定，**QML 页面 diff 为空**；不出现点将 / 禁将 / 选包编辑 | 自动+人工 |
| V6-20 | **同 IP 逐座位达标（C-09，官方形态）** | 两个同 IP 客户端先后入房，先测并行期降级、再测达标态 | 降级态只显房间级「存在同 IP 玩家」提示条、不指向具体座位；**达标态**：朱砂「同 IP」条**叠在玩家图片（头像区）之上**，与 `same_ip_with[]` 一致，且不与 `ReadySeal` 重叠；两种形态都不做限制、不误标未知 IP；**不得以降级态交付** | 自动+人工 |
| V6-21 | **房间页布局与聊天** | 1024×640 / 1280×800 / 1600×900 / 1920×1080 四档逐项测量；3 人 / 5 人 / 8 人三种席位；开关 `allow_chat` | `titleBarH/sideW/actionH/座位网格` 按 4.5.4 公式重排，无任何写死 px 值、无截断重叠、空位占位不跳动；座位区与右栏 `colGap=gapXl(24dp)` 呼吸间隙；踢人只在座位卡、底部条无踢人；座位数在信息卡只读带「（锁定）」、**房间参数创建后只读不可改**（2026-11-16）；聊天两 tab 频道串为权威值、关闭聊天时输入行隐藏且列表只读 | 自动+人工 |
| V6-22 | **建房参数完整落地（C-11 / S-13）** | 建房时分别改出牌时长（15 / 30 / 90 / 越界 91）、允许聊天、允许旁观、密码；抓包 + 进房后 `queryRoom()` 导出 `roomInfo` | 人数 / 房名 / 加密密码即时生效；`play_time_sec` / `allow_chat` / `allow_spectate` 经一次 `0x1046` 落地且 `RoomInfoBar` 显服务端真实值；越界回 `10002` 且显 15–90 范围；`seat_count` 传 0 不回 `10001`；S-13 到位后不再重复补发；**不用客户端乐观值冒充生效**；`play_time_sec` 不被当作 Ask 倒计时 | 自动+人工 |
| V6-23 | **快速加入无房不自动建房** | 构造三种场景：无可加入房 / 只有加密房与 PLAYING 房 / 有可加入 PREPARING 房，各点一次「快速加入」并抓包 | 请求体 `category="sanguosha_identity"`；前两种回 `RoomNotFound(2001)`、UI 弹中文提示 +「建立房间」直达按钮、抓包**零** `CreateRoomRequest`、房间数不变、不轮询不重试；第三种成功入房；`MockGameClient` 行为一致 | 自动+人工 |
| V6-24 | **防占座倒计时广播（官方标准 / D-02）与玩家信息** | ① 两客户端入房，仅 1 人不准备，观察双方界面与抓包；② 走完倒计时归零；③ 补丁未合流时临时态与合流后达标态各测一次；④ 逐座位单击查资料 | **达标态为默认**：`RoomTimerPush` 经 `deliver_public` 到达房间每个座位，双方 `PrepareDeadlineBar` / `GraceBar` 同步收缩且显「N s」，差 ≤1s；`kind=owner/offline` 分别驱动房主未开局与掉线宽限；归零后按 **S-19** 请离单人（含房主）、房主场景 `OwnerChanged` 自动转移、其余座位不动、房间保持 PREPARING（V6-28）；抓包确认**插件主动 `dismissRoom` 调用 0 次**、服务端主框架零修改、推送体为完整 wire 帧、200ms ticker 有节流；临时参考态仅并行期允许且标「参考」；`PlayerInfoCard` 只显 `queryProfile` 实际字段，无等级 / 称号 / 胜率编造，失败不弹空白框；`play_time_sec` 冒充倒计时次数为 0 | 自动+人工 |
| V6-25 | **踢人入口与命中区** | 房主 / 非房主各进一房，点非己座位踢人按钮与整卡 | 踢人按钮仅房主·非己可见、自己座位隐藏；点按钮走 `kickPlayer(seat)`（禁踢自己回 `2016`），点整卡走 `queryProfile()`，两者命中区不重叠；底部条无踢人；`OwnerChanged` 后按钮可见性即时同步 | 自动+人工 |
| V6-28 | **倒计时归零请离单人（D-03 / S-19 达标，★2026-11-16 单步直出）** | 8 人房 7 人已准备、1 人未准备，倒计时归零；未准备者为普通玩家 / 为房主 / 离线 三种；两客户端同观 | **普通玩家**：`RoomTimerPush(action=auto_kick)` + `AskLeave(8,auto=true)` → 目标**无条件自动** `leaveRoom()`（不弹对话框）+ Toast → 单人离场、`PlayerLeave(2)` 广播、该座位 240ms 反向清槽恢复空位卡、战报「XXX 已被请离，等待新玩家加入」；**房主本人**：同样自动 `leaveRoom()` → 框架 `transfer_ownership()` 按 `join_order` 选新房主 → `OwnerChanged(evt=7)` → 新房主金冠 / 非己踢人入口 / 开始按钮即时切换；**离线目标**：`KickSuggest(9,auto=true)` 推房主 → 房主客户端幂等自动回 `0x104E` 代踢（ticker 踢不了，2007 静默失败）；三种情形**其余座位与金色全员就绪横幅不动、房间保持 PREPARING、不跳页**；抓包确认**插件主动 `dismissRoom` 调用次数 0**、主框架 `src/**` 零修改、`auto` 位幂等、`degrade_final_pushed_` 每入座只推一次；房间变空（最后一人离房**点对点补发** `RoomDismiss` 知会）或 PREPARING 5 分钟超时才由框架自然 `dissolve()` 并广播 `RoomDismiss(10)`；界面不显「房间将解散」、无确认对话框残留 | 自动+人工 |
| V6-26 | **等待页官方形态（8 人 2 行 × 4 框）** | 8/7/5/3 人局各一房，四档视口量测；逐项截图比对 | 8 人局座位区为 **4 列 × 2 行**、上 4 下 4，位次 1…8 从左上到右下；3–7 人按 `cols/rows` 公式铺满且不跳动；**空位**显半透明暗黑人形剪影 + 虚线金框 +「等待玩家」；**玩家加入**后同一剪影 `opacity 0.22→1` 翻亮 + 金框 + 昵称 + 朱砂「未准备」，240ms 不闪白屏；**已准备**头像区右下显 `ReadySeal` 朱砂「准」印章 + 金「已准备 ✓」；**同 IP** 条叠在头像区之上（C-09 达标态）；**仅剩 1 人未准备**时显朱砂 `PendingReadyBanner`「剩余 M 秒后将被请离房间」+ 临界座位 2dp 朱砂红框 + 底缘「N s」；`allReady` 后红色横幅隐去、金色全员就绪横幅出现，二者互斥；头像区**不加载 `heroes/**`、不套 `r_h=3:4`** | 自动+人工 |
| V6-27 | **红色提醒与倒计时同源** | 两客户端入房，仅 1 人不准备，观察双方界面与抓包 | 双方 `PendingReadyBanner` 的 `M` 值与 `PrepareDeadlineBar` 的「N s」来自同一条 `RoomTimerPush`，差 ≤1s；`setReady(true)` / `PlayerLeave` / `RoomDismiss(10)` 推 `remaining_ms=0` 后红色横幅与红框立即清；不重复起 Timer、不编造秒数；`reduceMotion` 直接终态 | 自动+人工 |

---

## 7. 人机对战（PVE）与竞技场占位（F-20…F-23）

> ### ★第 7 章前置事实：竞技场为**计划性延后**，本期只做占位画面
>
> **竞技场匹配（0x1082/0x1084/0x1086/0x1088）服务端与客户端同步延后**（S10 范围），**不是缺陷**。`kHandlerTable`（`plugin_main.cpp:3771`）20 条 handler 中**无 0x108x**；`identity_arena` **已注册**进 `ModeRegistry`（故 `handle_get_mode_info` 返回的模式全集里一定有它，UI 不能"因为列表里有就当它可用"）；客户端 `game_client.cpp:77-80` 四个消息常量、`startMatch()` / `cancelMatch()` / `inMatch` / `matchWaitSec` **保留不动**，等待 S10 启用。
>
> **本期 UI 口径（强制）**：
> - 竞技场入口收进**大厅「竞技场」页签**（2026-11-12 信息架构修订，不再是首页独立卡）：页签内嵌 `ArenaSoonPanel` 漂亮占位画面（国风牌匾 + 中文说明，与 `MatchPage` `comingSoon` 态同源组件），由 `0x1040` 数据驱动渲染，**不调用 `startMatch()`、不排队计时、不实现入队/取消/匹配成功**；
> - **人机对战的匹配画面在本期交付**：`MatchPage` 的 `pve` 态（7.1），它只做「快速匹配到 AI」的过程表演，**不依赖竞技场任何消息**；
> - `MatchPage` 是为后续竞技场复用而设计的**第 15 个页面**，两套态共用一套几何与样式（3.8.6），S10 启用竞技场时只换数据源、页面零改动。
>
> **本章范围**：交付 PVE 人机对战（F-20…F-22，含 `PveSetupDialog` 与 `MatchPage` 的 `pve` 态）与竞技场占位画面（F-23 的 `comingSoon` 态）；竞技场匹配交互不设实现、不设功能验收。

### 7.1 人机对战（F-20、F-21、F-22）

**★与普通场的根本差异**：PVE 是**单机会话**（1 真人 + N−1 AI），**不存在等待玩家页面**——不建框架房间、无 `roomId`（恒 0）、无房主 / 准备 / 踢人 / 密码 / 房间号 / 房间列表、无 `setReady` / `startGame`；点开始后 AI 自动入局并直接开战。本节参数入口按 **6.1.0** 的 `identity_pve` 白名单，与 6.2 普通场完全隔离。

**★PVE 身份与 AI 节拍（2026-11-22 用户实测修订）**

- **身份不得固定为主公**：PVE 身份由 `config/sanguosha_rooms.json::identity_pve.identity_table` 驱动，与普通场共用 `IdentityRules`（如 5 人局恒为 1 主 1 忠 2 反 1 内），**本人座位由随机分配决定**，不得把 seat0 硬编码为主公。
- **身份以文字提示**：`GameStartPush` 后 `GamePage` 在中央区顶部弹一次性金框文字「**您当前的身份是〈主公/忠臣/反贼/内奸〉**」（`sgs.identityHint`，约 3.6s 淡出）；不再只靠座位卡小徽章，也不在选将候选卡上标「主公」（那只是主公候选池标识，与本人身份无关）。
- **AI 思考节拍**：服务端 `tick`（200ms/拍）对 AI 每个决策只做一件事，**有真人时每次决策随机 1–3s**（`next_think_delay_ms(kAiThinkMinMs, kAiThinkMaxMs)`），全 AI 会话 `kAiIdleThinkMs`（80ms）/ 决策；选将阶段每座位随机 2–3s（`kAiHeroThinkMinMs/Max`，按座位独立计时，多人并行思考）。禁止在单拍内连续执行全部 AI 决策——否则对局秒结束、玩家看不到对手出牌过程。

#### 7.1.1 开始入口与设置入口（★大厅「人机对战」页签，设置 + 开始按钮）

> ★2026-11-12 信息架构修订（用户定稿）：PVE 入口收进 `ModeLobbyPage` 大厅「人机对战」页签，形态为**配置摘要 + 「对战设置」+「开始对战」按钮**——点「开始对战」才创建会话开战（旧「首页模式卡一键直达」表述作废）。

| 交互 | 行为 |
|---|---|
| **首页点「身份局」大按钮** | 置 `lobbyCategory` + `selectedModeId` 进大厅（4.5.3 B）；★顶部页签**落在该大类的第一个场次**（`identity_normal` 普通场），**不是**直接跳「人机对战」——页签由 `modesOfCategory()` + `order` 驱动，不硬编码；用户点「人机对战」页签才进入 PVE 入口（2026-11-14 修正：原表述「切到人机对战」与"页签按 order 顺序、默认第一个"的实现相矛盾） |
| **「人机对战」页签** | 显示当前配置摘要（如「**5人·30s·标准包**」，`pveConfigSummary()` 口径；★紧凑分隔「·」不带空格——1024×640 下 `caption` 缩到约 11px，带空格的「5 人 · 30s · 标准包」实测被 elide 掉包名）+ 「对战设置」次按钮 + 「开始对战」主按钮 |
| **点「开始对战」** | 以当前配置立即 `createPveSessionWithConfig(cfg)`（0x1050）→ 置 UI 本地 `matching=true` → 进 **`MatchPage` 的 `pve` 态**（7.1.3，AI 按 300ms/位逐个加入）→ 收到 `pveSessionStarted()` 且最短展示时长满足 → 清 `matching` → 路由落到 `GamePage`（此时 `GameStartPush`/座位/主公身份已到）→ 先见「主公正在选将…」（AI 主公 2–3s）→ 本人 `AskPush(type=17)` 弹 `HeroPickDialog`（不压暗桌面）→ 全员选完 `GameStart` 统一亮将开战。**不弹建房对话框、不经过房间列表或等待页**（4.3） |
| **点「对战设置」** | 打开 **`PveSetupDialog`**（7.1.2），改本地默认值；保存后页签摘要即时刷新 |
| **结算页「再来一局」** | 复用同配置再次 `createPveSessionWithConfig()`（F-45 PVE 分支），同样经 `MatchPage`、无房间步骤；旧会话未回收（settle 窗口内）时**先 `leavePveSession()` 等 `pveSessionEnded()` 再重建**（直接 create 会被 10022 拒，★#191） |
| **结算页「返回大厅」** | 回大厅「人机对战」页签（**保留 `selectedModeId`**）；先 `leavePveSession()` 等 `pveSessionEnded()`（服务端已全清 `inRoom_` 等残留态）再清结算本地态路由（★#191 pending 链） |
| **PVE 会话事件** | `pveSessionStarted()`（0x104C `SessionStart=1`）、`pveSessionEnded()`（`Dismiss=3`，**单发去重**）；★**禁止监听 `roomDismissed()`**（PVE 无框架房间，该信号永不触发）；离开用 `leavePveSession()`（0x1052，无会话时早退不发） |

#### 7.1.2 `PveSetupDialog` 用户设置入口（★单机专属）

| 分组 | 控件 | 数据 / 取值 | 校验 |
|---|---|---|---|
| 对局 | 人数下拉 | 3–8，由 `modeInfo(identity_pve).min_seats/max_seats` 驱动（取不到时回落 `mode_ui.json` 的 `seatMin/seatMax`） | 越界按 `10002` 中文提示 |
| 对局 | 出牌时长下拉 | `15–90`，由**本地** `mode_ui.json` 的 `timeMin/timeMax` 驱动。★2026-11-14 修正：协议 `GameConfigBrief`（`codec::write_cfg`）字段 1–7 只下发 `play_time_sec` **实际值**，**不下发** `play_time_min/max` 区间，故区间只能取本地白名单；人数能走 `modeInfo` 是因为 `ModeInfo` 真带 `min_seats/max_seats`（field 3/4）。与 6.2 同口径 | 同上；**不等于 Ask 超时**（`ask_time_ms` 独立） |
| **用将** | **武将包多选**（复选格 `3.8.5`） | 包清单 = `sanguosha_rooms.json.identity_pve.hero_packs` 可用包 ∩ 本地 `sgs_core/data/heroes_standard.json` 的 `pack` 标识；武将条目数据 `heroInfo()` / `heroSkills()`（G-12） | 至少选 1 个包；未下发时按 6.3.1 本地镜像并标注来源 |
| **用牌** | **卡牌包多选** | `.card_packs` ∩ `cards_standard.json` 的 `pack` 标识 | 至少选 1 个包 |
| **点将** | **「选择武将」按钮 → `HeroPicker` 弹窗单选**（★#192）；设置页只显摘要「已点将：X」/「不指定（随机候选）」 | 本地 `heroes_standard.json`，hover 显中文技能 `desc`（复用 `HeroDetailCard` 数据源，8.2.5） | 点将被禁将列表包含时自动清除并给提示 |
| **禁将** | **「选择禁将」按钮 → `HeroPicker` 弹窗多选**（上限 8，★#192）；设置页只显「已禁 N / 8」+ 可点删除的 chips | 同上 | 禁用后**候选池剩余数 ≥ 人数**，否则红字 `danger` 提示并禁止保存；不得把候选池禁空 |
| 底部 | 「保存」`GiltButton` / 「取消」次按钮 | 保存落**用户态运行数据**（Qt `QSettings` / `AppConfigLocation` / `SGS_CONFIG_DIR`），**不在安装根内、不属 2.6.5 安装落盘清单**，不写源码树、不写安装目录、重装不覆盖（2.6.5 只读/可写划分） | 保存后立即刷新大厅「人机对战」页签的配置摘要「5 人 · 30s · 标准包」 |

★**对话框内不出现积分 / 等级 / 准入 / 防作弊 / VIP / AI 难度 / 身份配比任何控件**（6.1.0 红线 1：积分任何场次都不暴露给用户修改）。全部色值走 `SgsTheme`（3.8.6 新增矩阵行），零位图、零写死 px。

#### 7.1.2.1 `HeroPicker` 武将选择弹窗（★#192，2026-11-16 用户定稿）

**问题**：原实现把**全部武将**平铺在设置弹窗里（上下滚动 + 搜索），点将与禁将各一套列表，1024×640 下几乎看不到几行，用户明确要求改为「先弹武将对话框」。

| 段 | 形态 |
|---|---|
| 标题 | `PlaqueTitle`「点将」/「禁将」 |
| 顶部行 | 搜索框（**跨包**过滤，按名字 / id / 势力匹配）+ 禁将模式下的「**全选本包**」「**反选**」两枚次按钮 |
| 左列 | `SgsTabRail` **包名竖排 tab**（分组键 = `heroCatalog()` 条目的 `pack`，标签走 `AppUi.packLabel`）；当前包金框 + 左侧金竖条；切换 tab 清空搜索 |
| 右列 | `ListView` 武将行（`名称 · 势力 · N 血 [· 主公技]`），带滚动条；hover 底部显中文技能 `desc`（`heroSkills()` 同源，8.2.5） |
| 点将态 | **单选**：行首无勾选框，选中行底色 + 金条 + 金字；再点同一行取消（回到「不指定」） |
| 禁将态 | **多选**：行首 `☑ / ☐`；「全选本包」补齐当前包未选项、「反选」翻转当前包（两者都受 `banLimit=8` 与候选池下限约束，超限给 Toast） |
| 底部 | 状态行（点将=「已点将：X」；禁将=「已禁 N / 8 · 候选池剩余 M 名（需 ≥ 人数 K）」，越界转 `danger`）+「确定 / 取消」按钮行。★**两行布局**：1024×640 下状态文字与两按钮同行会超出框宽被 `clipContent` 两端裁掉（实测「已禁 3 / 8」左半与「取消」的「消」消失） |

**叠加方式（不进 `DialogLayer`）**：`DialogLayer` 同一时刻只挂一个 `dialogId`，而点将/禁将需要「设置弹窗 + 武将弹窗」两层共存且取消后编辑副本不丢 —— 故 `HeroPicker` 由 `PveSetupDialog` 以常驻实例 + `visible: root.pickerOpen` 叠加；`args` 每次打开换一份，初始化逻辑抽成 `loadArgs()`（`Component.onCompleted` / `onArgsChanged` / `onVisibleChanged` 三处调用），结果经 `accepted(result)` 回写 `applyPickerResult()`，点将/禁将互斥在弹窗内与回写处双重兜底。

**校验仍以设置页为准**：`banLimit` / `poolLeft ≥ seatCount` / 禁将去重 ≤8 在弹窗内先行提示，`validate()` 在保存时再统一把关（弹窗只是编辑入口，不是校验唯一来源）。

**诊断开关**：`--picker-mode <pick|ban>`（只改"先看哪种形态"，不发协议、不写业务状态）——禁将态必须先点「选择禁将」才可见，取「多选行 / 全选反选按钮 / 上限提示是否错位」的证据必须能直接钉进去。

★**S-16（插件侧，已落地 2026-11-12，零框架改动）**：基线 `PveCreateReq{1=req_id 2=seat_count 3=play_time_sec 4=dbg_seed 5=dbg_hero 6=dbg_seat}` **不含包类与禁将字段**，`pve_create_session()` 构造 `sgs::GameConfig` 时也未赋 `hero_packs` / `card_packs`。补齐动作已全部落地：① `PveCreateReq` 增 `hero_packs=7 / card_packs=8 / banned_heroes=9 / preferred_hero=10`（插件自定义协议，MINOR 只增不改，双端 `sgs_room.proto` 逐字同步）；② `handle_pve_create` 按 `sanguosha_rooms.json` 系统边界校验（包名 ⊆ 部署包、禁将 ≤8、`hero_db_size − 禁将 ≥ seat_count`、点将 ∉ 禁将，越权回 `10002`）；③ `gc.hero_packs` / `gc.card_packs` 赋值（`engine.cpp build_deck(cfg_.card_packs)` 已消费），`banned_heroes` 过滤候选池、`preferred_hero` 注入本人候选（`Engine::start()` 在 `setup_hero_selection()` 之后统一应用，**禁空整体回滚原池**——宁可忽略用户禁将也不能开不了局）；④ `PveCreateRsp` 回显 `hero_packs=6 / card_packs=7 / banned_heroes=8 / preferred_hero=9` 实际生效值供 UI 确认。**服务端主框架 `src/**`、`sdk/sdk-cpp/**`、`cmake/**` 零修改**，规则层 `sgs_core` 属插件 / 客户端可补范围。
★**C-13（客户端契约，已落地 2026-11-12）**：`modules/game` 已新增 `createPveSessionWithConfig(QVariantMap)`（扩展字段**只在非空时**写入，对老服务端等价旧路径）、解码 `PveCreateRsp` 回显（`pveEcho` 属性 + `pveConfigEchoed` 信号，**先 echo 后 `pveSessionStarted`**），`MockGameClient` 同步四件套（`createPveSessionWithConfig` / `heroCatalog` / `cardCountOfPack` / `heroPackId`）；旧 `createPveSession(seats, secs, …)` 6 字段签名**保留不动**，S-16 未部署时仍可开局。用户设置落 `SgsPvePrefs`（`AppConfigLocation/pve.json`，`SGS_CONFIG_DIR` 可覆盖，`QSaveFile` 原子写，**不写源码树、不写安装根**，2.6.5 只读/可写划分）。诊断开关（只改"先看什么"，不发协议）：`--dump-pve-prefs`（打印配置解析结果后退出）、`--set-pve-prefs "seat=…;time=…;hero=…;card=…;ban=…;pick=…"`（写用户态 + 回读打印，供 L2 门禁与人工复现 V7-6）。

#### 7.1.3 `MatchPage` · 匹配 AI 过程画面（★对标游卡十周年竞技场匹配界面）

**官方形态**：进入匹配后有独立全屏界面 —— 国风场景底 + 中央牌匾「正在匹配对手」+ 环形进度 / 沙漏 + 逐个点亮的对手席位 + 已等待计时 + 「取消匹配」按钮 + 底部模式说明。**本工程 PVE 态做成"快速匹配到 AI"**：不等待真人、不产生排队网络交互，只是把服务端建会话 / AI 补位的窗口可视化。

| 段 | 归一化 / 公式 | 内容与样式 |
|---|---|---|
| 全屏底 | `(0,0,W,H)` | `bg.base` + `InkScene` 全屏水墨（PVE 笔触），无位图（3.6） |
| 中央牌匾 | `panelW=clamp(0.44·W,420,640)`、`panelH=clamp(0.42·H,300,420)`，居中 | `GiltFrame` 双线金框 + 四角角花 + `bg.panel` + `PlaqueTitle` 书法金字「匹配对手」 |
| 环形进度 | 牌匾内上部 `(0.5-0.09, 0.08, 0.18, 0.36)`（★基准值；实现按牌匾内**流式排布**取尺寸——固定公式在 1024×640 的 300dp 矮牌匾里会与胶囊/状态字重叠，2026-11-12 实测后改为「内容流式居中、以四档视口无重叠为准」） | 暗金底环（自绘**圆角矩形描边** `Rectangle` + `goldDim`）+ 金弧（`Shape` + `PathArc` 半圆，**常态 `gold` / 匹配成功态 `goldBright`**），`rotation` **单属性动画**（3.7.4 性能红线，零 `Glow`/`Blur`/粒子）。★2026-11-14 修正：原写「`Shape` 暗金底环 + `gold.bright` 金弧」——底环实际用描边矩形（同为自绘、零位图，视觉等价），金弧常态是 `gold`，`goldBright` 专门留给成功态做视觉升级 |
| 座位胶囊行 | 牌匾内中部，`chipW=clamp(0.09·W,84,128)`、`chipH=1.25·chipW`、`gap=clamp(0.012·W,10,18)`，整行居中。★**`chipW` 只是上限**：8 人局 `128×8 + 18×7 = 1150 > 牌匾 640`，实际宽必须收缩为 `min(上限, (panelW − 2·内边距 − (n−1)·gap) / n)`（唯一实现在 `layout.js::matchChipWidth`，下限 40dp），否则首尾两枚被牌匾裁掉（2026-11-14 修正：原表只给单条公式，未校验总宽） | 第 1 枚「你」金框 + 自绘头像占位；其余 `seat_count−1` 枚「**AI · N 号位**」按 `aiJoinStepMs=300ms/位` **逐个由暗转金点亮**（240ms 过渡 + 轻微放大，★不随 `minShowMs` 均分，保证固定可见节拍）；空位不用 |
| 状态文字 | 座位行下方 | `font.title` 金，三段：`正在为您匹配 AI 对手…（已加入/总数）` → `已找到 N 位 AI 对手` → `准备进入对局`；书法光效用 3.7.1 `FontFx` `glowBreath`（**2 层半透明金矩形 `opacity` 呼吸**；★不复用 8.2.4 `PhaseGlowLabel`——它是"外层字号 +2 描边 + 内层描边"，在 `font.title` 上逐字累积漂移出重影，2026-11-12 实测） |
| 等待计时 | 状态文字右侧 | `text.dim` 显「已等待 N.N s」，**本地单调钟**，非服务端排队计时。★2026-11-14 澄清：`reduceMotion` 只作用于**动画**（胶囊直接全亮、环形进度不转、成功不渐隐），**计时数字仍真实走**——「已等待」是信息不是动效，隐藏它反而让用户失去等待感 |
| 底部说明 | 牌匾内底部 | `font.body` 米黄小字「人机对战 · 无需等待真人玩家」，与竞技场 `comingSoon` 态区分 |
| 右下操作 | 牌匾外右下 | 「取消匹配」`action.secondary`：清 `matching`、若会话已建则 `leavePveSession()`、**回大厅「人机对战」页签**（保留 `selectedModeId`，不回首页） |
| 左上 | 牌匾外左上 | 「返回」次按钮，行为同取消 |

**时序与性能**：① 点「开始对战」**立即发** `createPveSessionWithConfig()`，匹配画面只是覆盖等待窗口，**不人为延迟开战**；② `minShowMs = max(SgsTheme.timing.matchMinShowMs, aiCount×300ms + anim.turn)`（主题下限默认 **900**，允许 600–1500）保证「AI 逐个加入」完整演完；③ 退出条件 = `matching` 且（`pveSessionStarted` 已到 **且** 已展示 ≥ `minShowMs`）；④ **匹配成功过渡**：全部 AI 座位胶囊金框同时点亮 + 牌匾标题切「准备进入对局」+ 240ms 后清 `matching`；此时 `inGame=true`，路由落到 `GamePage`（★`Route` 中 `matching` 必须压过 `inGame`，且 `onGameStateChanged` **不得**提前清 `matching`，否则动画一闪而过）；⑤ 失败 / 取消立即退出并给中文 Toast；⑥ 并发动画 ≤3 组、每组新增 Item ≤6、只用 `x/y/scale/opacity/rotation/color`（3.7.4）；⑦ 8 人局 ≥55fps；⑧ `reduceMotion` 直接终态（★终态 = **动画**终态：胶囊全亮、环不转、不做渐隐；**不跳过** ② 的 `minShowMs`——否则会话还没建好就转页，会闪一下空白选将页）。

**★开局链路与普通场完全一致**：`createPveSession()` 之后服务端仍走 `Engine::start()` 同一条链 —— `assign_roles()` 随机身份 → `setup_hero_selection()` 候选池（按 S-16 的包与禁将过滤）→ `GameStartPush`（座位 / 主公身份先亮出）→ 主公 `ASK_HERO_PICK` → 主公应答后其余座位**同时**下发 → `on_all_hero_picked()` → `GameStart` 统一亮将开战（AI 选将 2–3s 随机、按座位并行）。UI 在 `GamePage` 内用 **`HeroPickDialog`（4.5.8）** 承载，不得为 PVE 另写选将页或跳过选将直接开战；`heroPicking` 由 `currentAsk.type=17` 推导，与 `sessionId` / `roomId` 无关。本人身份由 `AskPush` 字段 14（`self_role`）直接带入对话框（「您的身份是…」），主公已选武将由字段 16（`lord_hero_id`）带入；**不显示** AI 的倒计时，AI 座位只显「AI · N 号位 / 选将中 / 已选」。`GameStartPush` 与首条 Ask 的先后由服务端保证（同一次 tick 内先推开局再推选将），UI 不得假设 `players` 为空即异常。

### 7.2 竞技场（F-23）—— 本期只做漂亮占位画面

**本期交付**：竞技场入口收进 `ModeLobbyPage` 大厅「竞技场」页签（2026-11-12 信息架构修订），页签内嵌 **`ArenaSoonPanel`** 占位组件（与 `MatchPage` 的 `comingSoon` 态同源、同一套几何与 `GiltFrame` 牌匾构图），由 `0x1040` 数据驱动渲染，内容：

| 段 | 内容 |
|---|---|
| 牌匾标题 | `PlaqueTitle` 书法金字「竞技场」+ 右下朱砂 `SealTag`「筹备中」 |
| 主视觉 | 中央书法大字「**敬请期待**」（字号 `font.huge`——`font.calligraphy` 30dp 是牌匾标题号，作主视觉不够"大字"，2026-11-12 验收取证按 `font.huge` 60dp）+ 双层金描边 + 2 层半透明金矩形 `opacity` 呼吸（3.7.4 零 `Glow`） |
| 说明文字 | `font.body` 米黄多行：「待身份局普通场稳定后开放」「届时由系统自动匹配对手、按积分分场，无需建房」「当前版本不开放入队，欢迎先体验人机对战」 |
| 底部 | 「返回大厅」`GiltButton`（`action.primary`）——**仅 `MatchPage` `comingSoon` 态显示**（返回大厅）；大厅页签内嵌时 `showBackButton:false`（已在大厅，无需返回，避免死按钮） |
| 明确不做 | **不发 `0x1082 startMatch()`**、不排队计时、不显示人数 / 出牌时长 / 包类 / 积分任何输入、不显示 `MatchSeatChip` 点亮动画、不进入匹配流程 |

> ★构图归属（2026-11-12 落地核对）：上表「牌匾标题」段为**外壳构图**——`ModeLobbyPage` 与 `MatchPage` 各自照同一摆法复刻（`GiltFrame` + `PlaqueTitle` + 朱砂 `SealTag`，`Layout.matchPanelW/H` 同一套几何）；`ArenaSoonPanel` 本体 = 主视觉 + 说明文字 + 可选「返回大厅」（`showBackButton` 控制），两处共用、视觉零漂移。

**客户端既有代码保留不动**（四个消息常量 + 四个处理函数 + `startMatch`/`cancelMatch`/`inMatch`/`matchWaitSec`），等待 S10 启用，届时期望**零改动**生效。

**S10 启用时的完整流程（本期仅登记，不实现）**：

1. 入口 → `startMatch(crit)`（0x1082）→ 等 `matchStateChanged()`，读 `inMatch()` / `matchWaitSec()` 展示排队计时（复用 `MatchPage` 的 `pve` 几何，改为真人席位）；
2. `0x1086 ArenaMatchFoundPush` → 客户端置 `inMatch=false`、清计时 → 系统建房 → `roomStateChanged()`（`inRoom=true`）→ 满员自动开局 → `gameStateChanged()`（`inGame=true`）；
3. 取消：`cancelMatch()`（0x1084）；通知：`0x1088` → `arenaNotify(code,message)` → Toast。
4. **★UI 不提供建房参数**：竞技场由匹配系统自动建房、`seat_count` 系统锁定 5，UI 不显示人数选择；**积分门槛由服务端判定，UI 不提供积分输入**（6.1.0 红线 1）。
5. 失败提示：`10010` 未开放、`10011` 积分门槛不足、`10012` 未在队列/重复入队。

### 7.3 验收步骤

| 编号 | 验收项 | 方法 | 通过判据 | 自动/人工 |
|---|---|---|---|---|
| V7-1 | PVE 单实例整局 | 见本节 | GUI 创建 5 人 PVE，`MatchPage` 匹配画面 → AI 自动补位开局 → 打完整局到结算，`sessionId` 全程有值、`roomId` 恒 0，**全程无等待玩家页** | 自动+人工 |
| V7-2 | PVE 边界 | 见本节 | 3 人与 8 人各一局，人数下拉正确、`MatchSeatChip` 数量 = 人数、布局自适应、无 UI 截断 | 自动+人工 |
| V7-3 | PVE 再来一局 | 见本节 | 结算页点「再来一局」重新经 `MatchPage` 创建会话成功；全程无 `roomDismissed` 等待逻辑 | 自动+人工 |
| V7-4 | PVE 离开 / 取消匹配 | 见本节 | `leavePveSession()` 生效；`MatchPage` 点「取消匹配」清 `matching`、会话已建则离会、**回大厅「人机对战」页签**（保留 `selectedModeId`），无残留计时器 | 自动+人工 |
| V7-5 | **匹配 AI 画面（官方对标）** | 大厅「人机对战」页签点「开始对战」；四档视口量测；`reduceMotion` | 立即发 `createPveSessionWithConfig()`（不人为延迟）；`MatchPage` 显全屏水墨 + 金框牌匾 + 环形进度 + 逐个点亮的 AI 座位 + 三段状态字 + 本地计时 + 取消按钮；`pveSessionStarted` 且 ≥`minShowMs` 才转 `HeroPickPage`；动画只改 `opacity/scale/rotation`、并发 ≤3 组、8 人局 ≥55fps；四档无截断重叠、零写死 px | 自动+人工 |
| V7-6 | **PVE 用户设置入口** | 「对战设置」打开 `PveSetupDialog`，分别改人数 / 时长 / 武将包 / 卡牌包 / 点将 / 禁将并保存；抓包 | 6 类控件齐全且可用；S-16 / C-13 到位后 `PveCreateReq` 带 `hero_packs[]/card_packs[]/banned_heroes[]/preferred_hero`，服务端候选池与牌堆按此过滤；越界 / 候选池禁空 / 点将被禁时给中文 `danger` 提示且禁止保存；保存落用户态目录，**源码树与安装目录逐字节不变**；S-16 未到位时旧 6 字段签名仍可开局、选项标「待契约补齐」 | 自动+人工 |
| V7-7 | **普通场入口白名单** | 打开 `CreateRoomDialog` 与 `RoomPage` 配置面板，逐项清点；再打开 `PveSetupDialog` 对照 | 普通场**仅**房名 / 人数 / 出牌时长 / 允许聊天 / 允许旁观 / 加密+密码 6 类；**无**点将 / 禁将 / 武将包 / 卡牌包 / 等级 / 积分 / 防作弊 / VIP 任何控件（含禁用态）；只读「将池」`PackPanel` 有「由服务器统一设置」标注且无任何勾选 / 开关；两套对话框按 `mode_id` 隔离不共用默认值 | 自动+人工 |
| V7-8 | **积分全站零暴露** | 全 15 页 + 两个对话框逐页检索"积分 / 等级 / 准入 / 门槛"类输入控件；再测 `10011` 拒绝 | 任何场次均无用户可修改的积分 / 等级 / 准入控件；积分只在 `PlayerInfoCard` / 排行榜作**只读展示**；服务端拒绝入房给中文原因；`getScore` 只由服务端调用 | 自动+人工 |
| V7-9 | **竞技场漂亮占位** | 大厅切「竞技场」页签 | 页签内嵌 `ArenaSoonPanel`（与 `MatchPage` `comingSoon` 同源）：国风牌匾「竞技场」+ 书法大字「敬请期待」+ 朱砂「筹备中」印章 + 三行中文说明（牌匾 / 印章为外壳构图，`showBackButton:false`）；**抓包零 `0x1082`**、无排队计时、无人数 / 积分输入、不进匹配流程；入口仍由 `0x1040` 驱动（禁止硬编码隐藏） | 自动+人工 |
| V7-10 | **场次级配置数据驱动** | 在 `sanguosha_rooms.json` 增一个测试 `mode_id` 节点并改 `min_seats/max_seats`；再改**源码树** `resources/config/mode_ui.json` 白名单一行并按总体方案书 2.6.1 阶段五重新安装（禁止直接改安装根副本） | 首页大按钮 / 大厅页签自动增减、人数范围随之变化，**QML 与 C++ 零改动**；白名单按 `mode_id` 隔离生效；两个对话框无 `if (mode_id===...)` 硬分支 | 自动+人工 |
| V7-11 | 三子类不串台 | 普通场 / PVE / 竞技场三页逐项比对 | 普通场界面不出现 PVE 语义与包类编辑；PVE 界面不出现房号 / 房主 / 准备 / 踢人 / 等待页；竞技场为占位态且无任何参数输入；积分控件三处皆无 | 自动+人工 |


## 8. 对局主界面（F-24…F-34）

### 8.1 布局与座位环（F-24）

- **自适应 3–8 人**：中央区只排 `n = seat_count - 1` 个其他座位，本人恒在底部 `UserArea`（4.5.5）；逐人数槽位表与尺寸求解见 8.1.2 / 8.1.3，**禁止写死 8 人坐标表**。
- 本人视角：座位号按 `(seat - mySeat + N) % N` 映射到槽位，空位仍占槽位并渲染占位框（4.5.4 同纪律）；布局算法放 `qml/components/SeatRing.qml`，**QML 只算几何，不算规则**（1.3 约束①）。
- 中间区域：牌局信息条（第 N 轮 / 阶段 / 牌堆 `—`）/ 中央表演区 `stage` / 六段阶段进度条 / 最近事件展示位（`EventFxLayer`）。★协议不下发牌堆剩余张数（8.11.9），**不得显示总数**。
- 1v1 / 欢乐成双 / `N > 8` 由 8.1.2 的官方分区回退算法承担，同一组件按 `count` 参数化复用，不做模式分支。

#### 8.1.1 中央区域内部划分

| 子区 | 位置（相对 `CenterArea`） | 尺寸公式 | 1280×800 基准 |
|---|---|---|---|
| 内边距 | `padX=16`、`padY=12`、控件间距 `gap=12` | `dp` | — |
| 牌局信息条 `GameInfoBar` | `(padX, padY, infoBarW, 28)`，`infoBarW = min(centerW-2·padX, topRowLeft − padX − gap)` | 高 28dp；**宽度横向让位**给顶排座位（见下） | 8 人局 222 × 28、4 人局 421 × 28（全宽 992 仅在人少时取到） |
| AOE 结算队列条 | 水平居中，`y = stage.y + stage.h + 8`；宽 `min(700, ringW − 2·(seatW+34))` | 仅 AOE 时显示（8.11.6），高 32dp | 8 个目标位需 `96 + 8×62 + 8×7 = 648dp`。★原写 `(padX, padY+28+8, centerW−2·padX, 32)`：该 `y≈48` 与顶排座位（`padY + 0.025·centerH ≈ 26`）正面相撞，且塞进 `stage`（369dp）会横向溢出并把牌面压成 94dp，故改挂在 `stage` 正下方的中央空带（D8-13） |
| **中央表演区 `stage`（给牌的处理区）** | 中心 `(centerW/2, 0.52·centerH)` | `stageW = clamp(round(0.36·centerW), 280, 420)`；`stageH = clamp(round(0.24·centerH), 110, 170)` | **369 × 124**，矩形 `(327.5, 206.3)–(696.5, 330.3)` |
| 阶段进度条 `PhaseIndicator` | `(0.20·centerW, centerH-padY-24, 0.60·centerW, 24)` | 六段（准备/判定/摸牌/出牌/弃牌/结束） | 614 × 24 |
| 牌堆位 / 弃牌位 | `stage` 左上、右上角内缩 8dp | 各 **48 × 64**，自绘 `CardBack.qml`（3.6），角标 `?` | 48 × 64 |
| **出牌指示线层 `TargetLineLayer`** | 覆盖整个 `CenterArea`（z=20，`EventFxLayer` 同层） | 由 `EVT_CARD_USE` / `EVT_CARD_MOVE(reason=steal/gain)` / 技能发动 / 求桃触发；起点=来源座位中心，终点=每个目标座位中心 | 朱砂+金双线贝塞尔箭头，多目标分叉（10.3.4）；**不吃鼠标** |
| 回合出牌计时条 `PlayTimerBar` | `(padX, padY+28+2, infoBarW, 18)`，条身贴行顶 6dp | **条高 6dp**；行高 18dp（非本人回合改显文字要占 12dp 字位） | **中央区全局概览条**（8.6.1）；随 `timeout_ms` 收缩，<25% 转 `danger`。★官方主视觉是**每个座位图下方的 `SeatTurnStrip`**（8.2.4），本条与 Ask 浮层 `CountdownBar` 同源不重复计时 |
| Ask 浮层（**只渲染选项 / 选牌 / 选目标内容**） | 中心 `(centerW/2, 0.72·centerH)` | `w=clamp(0.62·centerW,420,680)`、`h=clamp(0.34·centerH,160,220)` | 635 × 175；★**不承载提示文字、倒计时条与确定/取消/结束按钮**——三者统一在用户区 `PromptStrip`（4.5.5 / 8.8.2） |
| 座位单位 `SeatUnit` | 见 8.1.2–8.1.4 | 见 8.1.3 | 见 8.1.4 |

`stage` 同时是**座位求解的禁入矩形**：所有座位单位矩形与 `stage`（外扩 `gap`）不得相交，保证出牌/判定/技能表演不被常驻武将卡压住。`TargetLineLayer` 与 `EventFxLayer` 是**临时表现层**，允许跨越 `stage` 与座位卡，但不占常驻布局、不改变任何几何（4.5.5 红线 2）。

> ★**D8-17（顶部常驻条水平让位）**：本节原写信息条「全宽 `centerW-2·padX`」、计时条「`padY+28+8` 全宽」，与 8.1.2 / 8.1.4 的顶排 `topY = padY + 0.025·centerH = 25` **几何上无法共存**——信息条占 12–40、计时条占 48–54、顶排占 25–194，三条带正面相交。实测（1280×800、8 人局）顶排座位卡整齐切断信息条金色下边框，重叠 19dp。
> 处置选择「**让宽度、不让高度**」：8.1.3 红线 ③ 与 V8-43 都要求 8.1.4 坐标表零改动、3–8 人 `seatW` 恒 127（武将牌尺寸 1–8 人一致），若把顶排下移 15dp 必然压缩 `seatW`（实测会从 127 掉到 106），与官方观感与本表基准都冲突；故改为顶部两条**横向收在最左一张顶排座位卡的左边再退 `gap`**：
> ```
> topRowLeft(cw, nTop, seatW) = (cw − (nTop·seatW + (nTop−1)·gapTop)) / 2
> infoBarW = clamp(round(min(cw − 2·padX, topRowLeft − padX − gap)), 160, cw − 2·padX)
> ```
> 基准 1024：3 人 / 5 人 / 7 人 = 321、4 人 = 421、6 人 / 8 人 = 222（三项文字 约 190dp 仍放得下）。★因宽度随人数变化，信息条**只承载 8.1.1 规定的三项**（第 N 轮 / 阶段 / 牌堆 `—`），「你的回合」「等待 N 号位操作」下沉到 8.6.1 的 `PlayTimerBar`（非本人回合改显）；计时条行高随之取 18dp（6dp 条身 + 12dp 字位），行底 60 < 8 人局最上一张侧列座位 `y=61.25`。判据：`check_s10_ch8_runtime.py` L2 `R2/R4/R1b` 全部对齐 8.1.4 基准（92 / 45 全绿）。

#### 8.1.2 官方十周年分区座位布局（3–8 人，★绝不排成一行）

**★按游卡《三国杀 Online》十周年版本的 `layoutSeatUi` 定稿**：官方采用**顶排 + 左侧列 + 右侧列**的分区排座，不是按圆周角度均分排座：

- **2/3 人**：仅顶排（其他座位 1 / 2 席）
- **4–6 人**：左右各 1 席，顶排 1 / 2 / 3 席
- **7/8 人**：左右各 2 席，顶排 2 / 3 席
- **座次顺序**：**右列自下而上 → 顶排自右向左 → 左列自上而下**，对应官方逆时针回合顺序（主公 1 号位起，2 号右手位、3 号右二、4 号右三、5 号正对面、6 号左三、7 号左二、8 号左手位）
- 顶排间距 = 剩余宽度的 **7%**，侧列间距 = 剩余高度的 **16%**；顶部留白 `23@900` 画布、侧列偏移 `25@1600` 画布
- **自机位于右下**（桌面视角），**武将牌尺寸 1–8 人保持一致**

> 官方距离表（1↔2/8 = 1、1↔3/7 = 2、1↔4/6 = 3、1↔5 = 4）与本分区的环上步数一致；`DistanceTag`（8.11.2）显示值必须与 `distanceTo()` 一致，UI 不自算距离。
> ★本工程因底部 `UserArea` 独占整行（手牌 / 装备 / 操作集中）而将自机武将框置于用户区右侧（4.5.5），这是**已定稿的架构适配**，不返工；中央区只排 `n = seat_count − 1` 个其他座位，分区形态与官方一致。

**人数 → 分区表**（`n = N − 1`，恒满足 `nTop + 2·nSide = n`）

| 总人数 `N` | 其他座位 `n` | 顶排 `nTop` | 左右各 `nSide` | 形态 |
|---|---|---|---|---|
| 2 | 1 | 1 | 0 | 仅顶排 1 席 |
| 3 | 2 | 2 | 0 | 顶排 2 席 |
| 4 | 3 | 1 | 1 | 顶 1 + 左右各 1 |
| 5 | 4 | 2 | 1 | 顶 2 + 左右各 1 |
| 6 | 5 | 3 | 1 | 顶 3 + 左右各 1 |
| 7 | 6 | 2 | 2 | 顶 2 + 左右各 2 |
| 8 | 7 | 3 | 2 | 顶 3 + 左右各 2（标准满员） |

**统一坐标公式（比例化，禁止写死 px）**

```
输入：centerW, centerH, N, seatW, unitH = seatW/r_h, padX, padY
nTop / nSide  ← 上表（N>8 见回退）
gapTop  = 0.07 · centerW                       // 官方：顶排间距 = 剩余宽度 7%
topY    = padY + 0.025 · centerH              // 官方：顶部留白 23@900 画布
sideIn  = 0.016 · centerW                     // 官方：侧列偏移 25@1600 画布
gapSide = 0.16 · (centerH - unitH)            // 官方：侧列间距 = 剩余高度 16%
xL      = padX + sideIn
xR      = centerW - padX - sideIn - seatW
rowW    = nTop·seatW + (nTop-1)·gapTop
top[i]  = ((centerW - rowW)/2 + i·(seatW + gapTop), topY)     // i = 0..nTop-1，从左到右
侧列 y： nSide = 0 → 无
         nSide = 1 → [(centerH - unitH)/2]
         nSide = 2 → y0 = (centerH - (2·unitH + gapSide))/2，ys = [y0, y0 + unitH + gapSide]
right[j] = (xR, ys[j])（从上往下）
left[j]  = (xL, ys[j])（从上往下）

★k = 1…N-1 的槽位顺序（右列自下而上 → 顶排自右向左 → 左列自上而下）：
  slot  = reversed(right) ++ reversed(top) ++ left
  k     = (seat - mySeat + N) % N
  rect  = slot[k-1] 为 (x, y, seatW, unitH)；rotation = 0（所有座位卡保持正立）
```

- 空位（`players` 中不存在该 `seat`）**仍占槽位**并渲染占位框（4.5.4 纪律），人数变化布局不跳动。
- **回退**（`N = 2` 或 `N > 8` / 1v1 / 欢乐成双）：`nSide = clamp(round((N-1)/4), 0, 2)`、`nTop = N-1-2·nSide`；顶排超过 5 席时把 `gapTop` 按 `max(gap, gapTop·5/nTop)` 收紧；仍不可行走 8.1.3 降级链。同一组件按 `count` 参数化复用，不做模式分支。
- 组件落位 `qml/components/SeatRing.qml`，输入 `count / seatW / unitH / centerW / centerH / stage / mySeat`，输出每座位 `x/y/rotation`；**QML 只算几何，不算规则**（不违反 1.3 约束①）。

#### 8.1.3 座位尺寸求解算法（★按视口自动算武将图大小）

```
输入：centerW, centerH, N, mySeat, r_h, padX=16, padY=12, gap=12, stage(禁入矩形)
常量：seatW_max = 156dp，seatW_min = 64dp（均乘 s）
for seatW = seatW_max downto seatW_min (步长 1dp):
    unitH = seatW / r_h
    按 8.1.2 的官方分区公式生成 n = N-1 个 rect
    if 任一 rect 越出 [padX, centerW-padX] × [padY, centerH-padY]  → continue
    if 任一 rect 与 stage 外扩 gap 后相交                          → continue
    if 任意两 rect 之间的间距 < gap                                → continue
    return (seatW, unitH, rects)          // 首个可行解即最优（最大可读尺寸）
降级：seatW_min 仍不可行 →
      ① stage 缩小一级（stageW×0.85、stageH×0.85）重试；
      ② 仍不可行 → 隐藏非关键叠层（距离胶囊、装备文字缩写）重试；
      ③ 仍不可行 → 显示"分辨率过低"提示，按 seatW_min 强制布局（不重叠优先）
```

**红线**：① `seatW` 是**计算结果**，不是常量表；② 每个人数都用同一算法，禁止写死 8 人坐标表（8.1）；③ `stage` 必须参与约束，否则 8 人局会压住出牌表演；④ 该算法只依赖视口与人数，**不依赖任何游戏规则**。

> ★基准视口下 `seatW` 由**顶排底边与 `stage` 禁入矩形**共同约束，3–8 人求得同一值（8.1.4 全为 127），与官方「武将牌尺寸 1–8 人保持一致」一致；其它视口仍按本算法实时重算，不得写死该值。

#### 8.1.4 1280×800 基准下的完整数值表（官方十周年分区）

（`centerW=1024`、`centerH=516`、`r_h=0.75`、`stage=369×124` @ `(327.5,206.3)–(696.5,330.3)`，`padX=16 / padY=12 / gap=12`；`k` 为相对本人的逆时针步数，`k=1` 即 2 号位）

| 总人数 | 分区 | `seatW` | `unitH` | 各座位矩形 `(x1,y1)-(x2,y2)`（相对中央区） |
|---|---|---|---|---|
| 3 | 顶 2 + 左右各 0 | **127** | 169 | `k1 (548,25)-(675,194)`；`k2 (349,25)-(476,194)` |
| 4 | 顶 1 + 左右各 1 | **127** | 169 | `k1 (865,173)-(992,343)`；`k2 (448,25)-(576,194)`；`k3 (32,173)-(159,343)` |
| 5 | 顶 2 + 左右各 1 | **127** | 169 | `k1 (865,173)-(992,343)`；`k2 (548,25)-(675,194)`；`k3 (349,25)-(476,194)`；`k4 (32,173)-(159,343)` |
| 6 | 顶 3 + 左右各 1 | **127** | 169 | `k1 (865,173)-(992,343)`；`k2 (647,25)-(774,194)`；`k3 (448,25)-(576,194)`；`k4 (250,25)-(377,194)`；`k5 (32,173)-(159,343)` |
| 7 | 顶 2 + 左右各 2 | **127** | 169 | `k1 (865,286)-(992,455)`；`k2 (865,61)-(992,230)`；`k3 (548,25)-(675,194)`；`k4 (349,25)-(476,194)`；`k5 (32,61)-(159,230)`；`k6 (32,286)-(159,455)` |
| 8 | 顶 3 + 左右各 2 | **127** | 169 | `k1 (865,286)-(992,455)`；`k2 (865,61)-(992,230)`；`k3 (647,25)-(774,194)`；`k4 (448,25)-(576,194)`；`k5 (250,25)-(377,194)`；`k6 (32,61)-(159,230)`；`k7 (32,286)-(159,455)` |

> 表中数值是**验收基准**，不是硬编码常量；程序必须按 8.1.3 在运行时重算。V8-23 用本表做断言（允许 ±1dp 取整误差）。8 人局 `k1…k7` = 右下 → 右上 → 顶排右 → 顶排中 → 顶排左 → 左上 → 左下，严格对应官方「2 号右下 → 8 号左下」逆时针座次与「顶排 3 + 左右各 2」形态。

#### 8.1.5 中央表演区 `stage`（给牌的处理区）

- 保留尺寸：**`0.36·centerW × 0.24·centerH`**，clamp `[280,420] × [110,170]`，中心 `(0.50, 0.52)`；基准 369 × 124。
- 内部三段（横排）：`出牌者位`（左，`0.22·stageW`，显示来源座位 + 牌）→ `牌面展示位`（中，`0.56·stageW`，`CardFrame` / 手牌大图）→ `目标位`（右，`0.22·stageW`，显示目标座位与结果符号）。
- 顶部叠 AOE 队列条（8.11.6），底部叠 `FontFx` 文字特效（3.7，零位图）。
- 演出内容：`EVT_CARD_USE` / `EVT_JUDGE` / `EVT_SKILL_FIRE` / `EVT_CARD_MOVE` / AOE 结算 / 濒死求桃；所有飞行、飘字、连线动画**只在此矩形内**（10.3）。
- ★`stage` 是**常驻可见区**：Ask 浮层虽临时覆盖，但必须居中偏下且半透明压暗，收起后 `stage` 立即完整可见（V8-27）。

### 8.2 武将框（F-25）

- 大图：`image://sgs/hero/<hero_id>`（`hero_id` 形如 `liubei` 或 `liubei@standard`），统一走 `SgsArtProvider`（3.4）。
- 无图占位：**浅色（宣纸米白）背景 + 正中暗黑人形剪影**（`HeroSilhouette.qml` 自绘），叠加中文武将名（`heroName`）与势力字（`kingdomName`）；**占位框与图框完全同尺寸**（3.5）。
- 血条 `HpBar`：`hp/maxHp`，格数按 `maxHp` 动态生成；护甲（`armor`）位预留（S10 恒 0，仅占位不显数字）。
- 手牌数：他人显 `handCount`（张数，**不显具体牌**，可见性矩阵（他人只显张数））；本人手牌由 `handCards` 模型渲染。
- 势力 / 武将名 / 勾玉血槽 / 身份 / 位次汉字 / 装备 / 判定 / 状态 / 身份推测下拉框的**逐项锚定坐标**见 8.2.1（他人）、8.2.2（本人）；固定宽高比见 8.2.3。★#193：手牌「当前/上限/范围/需弃」在手牌区右上角（4.5.5），`SkillRail` 在 `PlayStrip` 右缘。

#### 8.2.1 他人武将卡 `SeatUnit` 内部控件布局（★叠层规格）

所有坐标以 `SeatUnit` 自身宽 `W`、高 `H = W/r_h` 为基准，写成归一化比例；`s` 只作用于字号与描边。

| 控件 | 归一化位置 `(x, y, w, h)` | 内容 | 数据源（已落地） | 样式 / 交互 |
|---|---|---|---|---|
| 势力色细条 | `(0, 0, 1, 0.015)` | 2dp 色条 | `kingdom` / `kingdomName` | `SgsTheme.color.kingdom.*`；未知势力显示 `?` 灰底（V8-13） |
| 顶部横幅 | `(0, 0.015, 1, 0.135)` | 三段：位次汉字 / 昵称 / 身份下拉 | `seat` / `nickname` / `role` | 半透明深底 + 1dp 金描边 |
| ├ 位次汉字 | `(0.02, 0.02, 0.24, 0.11)` | `SgsSeat.cn(seat)` +「号位」，如「五号位」 | `seat` | 12sp 粗体；`seat+1` 口径 |
| ├ 玩家昵称 | `(0.26, 0.02, 0.52, 0.11)` | 昵称，超出省略号 | `nickname` | 11sp；`js/format.js` 纯展示截断 |
| └ 身份标记下拉框 `IdentityGuess` | `(0.79, 0.02, 0.19, 0.11)` | 默认「?」+ 小箭头 | **纯本地标注** | 见下方红线 |
| 判定区 `JudgeStrip` | `(0.24, 0.15, 0.52, 0.10)` | 最多 3 枚 `JudgeMark`：单枚 `0.16W × 0.10H`，间距 4dp，显牌名（`闪电`→「闪」单字缩写） | `judgeArea`（G-05） | 自绘圆角矩形 + 类型色边框；**禁止用图片**（3.6）。★原写 `(0.02, 0.15, 0.96, 0.12)` × 3 枚 `0.30W`：该行两端已被势力徽（0.03–0.23W）与身份徽（0.79–0.99W）占住，3 枚必然压住两个角标，故收窄到中部（2026-11-14 实测） |
| 武将图 / 占位 | `(0, 0.15, 1, 0.57)` | `image://sgs/hero/<heroId>`；无图显中文名 + 势力色底 | `heroId` / `heroName` | ★源图已由 `SgsArtProvider` 归一化到 `r_h=3:4`（3.6）；此处 `fillMode: PreserveAspectCrop` 二次居中裁切填满图区、焦点 `focusHero=0.30` 保头部，**不拉伸、不留黑边**（8.2.3）；主公座位加金色双线描边（8.11.1）。图区下沿 `y=0.72` 即「武将图片下面」 |
| ├ 势力徽标 | `(0.03, 0.155, 0.14W, 0.14W)` | 势力单字（蜀/吴/魏/群/晋/神/?） | `kingdomName` | 势力色底 + 白字。★原写 `(0.03, 0.17, 0.20W, 0.20W)`：`0.20W` 在 `r_h=0.75` 下等于 `0.15H`，纵向占 `0.17→0.32H`，而下一条 `EquipMini` 从 `0.27H` 起 —— **方案书自身重叠 0.05H**（实测「武」被压掉上半），故缩小并上移（D8-9） |
| ├ 装备文字竖排 `EquipMini` | `(0, 0.27, 0.22W, 0.45H)` | 5 行，每行 `〈武/防/−/+/宝〉〈装备名首 2 字〉` | `equipSlots`（G-06，长度恒 5） | 每行 `0.22W × 0.09H`（合计 `0.45H`，末行止于 `0.72H` 不进条区）；空槽显「—」；按框宽自适应缩字号（`Text.Fit`，下限 6dp）。★**不再挂「范围 N」**：`0.22W≈32dp` 装不下「武青龙 范围3」，实测整行 elide 成「武…」连牌名都看不见；范围已由 8.4.1 装备栏第 ④ 段与 8.11.2 距离胶囊表达（D8-10）。**一律文字，无图片** |
| ├ 状态标记横排 `StatusMarks` | `(0.24W, 0.58, 0.52W, 0.12H)` | 横置 / 翻面 / 托管 / 离线 / 逃跑 / 阵亡，最多 5 枚，每枚 `0.10W` 见方 | `chained/flipped/trustee/online/fled/alive` | 自绘 `Shape`，按固定顺序排列（3.2）。★原写**竖排** `(0.80W, 0.17, 0.20W, 0.45H)`：与同表的 `RoleBadge`（`0.79W, 0.17`）**同一锚点**，必然互相遮盖；右列又被技能 chips 占满 → 改横排贴武将图下沿，左让 `EquipMini`、右让技能 chips（D8-8） |
| ├ 距离胶囊 `DistanceTag` | `(0.36W, 0.44, 0.28W, 0.10H)` | 数字 = `distanceTo(mySeat, seat)` | G-16 已落地 | ≤ `attackRangeOf(mySeat)` 用高亮色，否则暗色；与 `queryLegalTargets()` 必须一致（V8-14）。★原写 `0.70H`：与 `0.72H` 起的条区只差 2dp，实测压字；且 `0.58H` 起要让给状态标记横排 → 上移到武将图腰部（D8-11） |
| **`SeatTurnStrip`（下挂复合控件）** | `(0, 0.72, 1, 0.125)` | **呼吸空间 → 带光效阶段文字 → 倒计时条** 三段紧挨（8.2.4） | `turnSeat` / `phaseId` / `askTimeMsDefault`（C-04）/ 本人 `currentAsk.timeout_ms` | ★官方十周年形态：**阶段文字紧贴计时条上方、计时条在武将图下方并留呼吸空间**；零位图、零 `Glow`；非当前回合座位为暗态 |
| 底部信息带 | `(0, 0.845, 1, 0.155)` | 两行（压缩以容纳 `SeatTurnStrip`） | — | 深底 + 上 1dp `gold.dim` 描边 |
| ├ 行 1 | `(0.03, 0.852, 0.94, 0.068)` | 左：武将中文名；右：`手牌 N 张` | `heroName` / `handCount` | 12sp / 10sp；他人**不显具体牌**（可见性矩阵） |
| └ 行 2 | `(0.03, 0.922, 0.94, 0.072)` | `HpBar` 勾玉血槽（按 `maxHp` 动态格数）+ 护甲预留位 | `hp` / `maxHp` / `armor` | 单枚 `0.09W × 0.09W`，间距 4dp；**禁止写死 4 格** |
| 身份徽标 `RoleBadge` | 武将图右上角 `(0.79W, 0.17, 0.20W, 0.20W)` | 主/忠/反/内/? | `role` / `roleName` / `roleRevealed` / `alive` | 本人恒显；他人仅在 `roleRevealed` 或阵亡后显真身份，否则「?」灰底（8.3） |
| 技能 chips（只读） | 武将图右缘 `(0.78W, 0.30, 0.22W, 0.40H)` 竖排 | `SkillChip` 技能中文名 + 类型角标 | `heroSkills(heroId)`（G-12） | 点击/悬停弹 `SkillTooltip`（中文 `desc` 全文）；**不判断"能否发动"**（8.10 红线） |
| └ 技能发动状态 | 同上位置叠加 | 技能发动 / 已用状态标记 | `EVT_SKILL_FIRE`(12) / `EVT_ASK_ANSWERED`(19) | ★官方对标：他人技能**也要标记**——技能名常驻只读 chip；发动时金光脉冲 240ms + 来源→目标指示线；限定技/觉醒技已用后置灰加「已发动」角标（本地状态，不上传、不入录像）；**不判断"能否发动"**（8.10 红线） |
| 回合高亮 / 目标高亮 | 整卡外框 | `TurnRing` 发光 / `TargetHighlight` 外圈 | `turnSeat` / `queryLegalTargets(cardId)` | 高亮集合**只能**来自 C++ 查询，禁止 QML 自算（8.9） |

**★身份标记下拉框红线**：这是玩家给**他人**做的本地身份推测标注（主/忠/反/内/?），**不是服务端身份**。必须：① 只存在 QML 本地状态（`Map<seat, guess>`），不写 `state_`、不上传、不进录像、不影响 `state_fp`；② 视觉用**虚线描边 + 小字"推测"**与服务端 `RoleBadge` 明显区分；③ `roleRevealed==true` 或阵亡后自动锁定为服务端真身份、下拉禁用；④ 本人座位与回放页不显示该控件；⑤ 不得作为任何合法性判断输入。

**★勾玉血槽与手牌数的官方样式（逐项定稿）**

| 控件 | 官方形态 | 本工程自绘实现（零位图） |
|---|---|---|
| 勾玉 `HpBar` | 一串**朱红实心勾玉**（水滴/菱形，非方块条）；空心为暗褐描边；主公勾玉带金边；受伤时末枚碎裂动画 | `Shape` 自绘「上尖下圆」勾玉路径：实心 `color.hp.full #C0392B` + 1dp 高光、空心 `color.hp.empty #4A3A2A` + 1dp `gold.dim` 描边；主公整槽外加 1dp `gold.bright` 金框；单枚尺寸 `0.09W × 0.09W`（他人）/ 16×16（本人），间距 4dp；**格数恒按 `maxHp` 动态**，禁止写死 4 格（3.2 / V8-2） |
| 体力变化 | 掉血时对应勾玉由右向左逐枚碎裂 + `−N` 飘字；回血由左向右逐枚点亮 | 240ms 逐枚过渡（3.8.3），与 `EVT_DAMAGE` / `EVT_RECOVER` 同队列串行；`reduceMotion` 时直接切换 |
| 他人手牌数 | 武将旁**小牌堆图标 + 数字**，不是纯文字 | 自绘叠放牌背 `Shape`（≤3 层）+ `手牌 N 张` 数字胶囊（`bg.control` 底 + `gold.dim` 边 + 米黄字），位于底部信息带行 1 右侧；**只显张数不显具体牌**（8.2 / 可见性矩阵） |
| 本人手牌「当前/上限」 | 用户区武将框底部统计行 | 「**4/4**」形式（`handCards.count / handLimitOf(mySeat)`，G-17 权威值）；当前 > 上限时数字转 `danger` 并附「需弃 M 张」（8.11.4）；弃牌态与 Ask 面板顶部同源，**不重复计算** |
| 护甲位 | 官方军争护甲标记 | 金色小盾 `Shape` 占位，S10 恒 0 不显数字（8.11 核对表 #4） |

#### 8.2.2 本人武将框 `MyHeroFrame`（内部叠层，★与 `SeatUnit` 布局不同）

`162 × 216`；`image://sgs/hero/<heroId>` 铺底（`PreserveAspectFit`，比例 `r_h`），无图时中文名 + 势力色底占位（同尺寸）。

★**与官方十周年一致、且与他人武将卡（`SeatUnit` 8.2.1）刻意不同**：他人的势力徽标在图内左上、武将名在底部信息带；**本人的「势力 + 武将名」横排在同一个 `HeroNameTag` 里，位于武将图片左上角、约一半漏出图片外**。

| 叠层 | 位置（相对框） | 尺寸 | 内容 |
|---|---|---|---|
| **`HeroNameTag`（势力 + 武将名横排）** | `(-0.10·w, -0.05·h, W_tag, 0.13·h)`，`W_tag = clamp(内容宽, 0.42·w, min(0.78·w, 0.72·w))` → 基准 `(-16, -11, 68…117, 28)` | 左半 / 上半**漏出武将图片外** | 「**蜀 刘备**」横排：左 `kingdomName` 单字势力徽（势力色底 + 米黄字，26×24）→ 紧右 `heroName` 书法字（16sp 粗体）；整条 `bg.panel` + 1dp `gold.bright` + `radius.sm` + 右下角微投影（纯 `Rectangle`，零 `DropShadow`）。主公加金「主」角标。★**宽度按内容自适应而非定宽**：`0.78·w` 只是上限，且右边界**不得超过 `0.62·w`**（右上角行起点）——若按 0.78·w 画满，右缘到 0.68·w 会盖住「N 号位」首字（实测「未」被压掉一半），与本表「不重叠」自相矛盾（8.12 缺陷 D8-5） |
| 武将图主体 | `(0, 0, 162, 164)` | 铺满上部（**不再从 y=30 起**） | 大图 / 占位；`HeroNameTag` 叠在其左上并溢出框外 |
| 右上角行 | `(0.62·w, 0.02, 0.36·w, 0.11·h)` | 基准 58×24 | 左「**N 号位**」汉字（`SgsSeat.cn(mySeat)`，`seat+1 → 一~八`），右 `RoleBadge` 身份徽标（**本人恒显**，主公加金「主」角标）；与 `HeroNameTag` 分处左上 / 右上，不重叠。★行内**必须用 anchors 双向夹紧**（身份徽贴右缘、位次文字占剩余宽度并按字号自适应）：58dp 减去徽标只剩约 30dp，固定宽 `Row` 会让身份徽越出框外并把位次文字压住（实测越界 6dp） |
| 状态标记行 | `(4, 34, 100, 20)` | 每枚 20×20 | 横置 / 翻面 / 托管 / 离线 / 逃跑（`selfSeatInfo`） |
| 底部信息带 | `(0, 164, 162, 52)` | 一行 + 预留 | 深底 + 上描边 |
| ├ 行 1 勾玉血槽 | `(4, 164, 154, 22)` | 22 | `HpBar` 按 `maxHp` 动态格数（单枚 16×16，间距 4dp）+ 护甲预留位；`hp/maxHp`；★**不再重复武将名**（已并入 `HeroNameTag`） |
| └ 行 2/3 预留 | `(4, 186, 154, 30)` | — | ★#193：手牌计数（当前/上限/范围/需弃）已迁到**手牌区右上角**（GamePage `playStrip` 内 Column，4.5.5），本框不再重复显示；保留 `handCount`/`handLimit` 属性供 `detailInfo()` hover 详情 |

★**本人技能按钮不在本框**：`SkillRail` 已移到手牌区 `PlayStrip` 右缘、从右下往上竖排（4.5.5 / 8.8.1 / 8.10.2），本框内不再有 `SkillRail` 叠层。

> ★`handLimitOf(seat)` 已在 `modules/game` 落地（G-17 / 附录 A.3），是**权威值**；8.11.4 的弃牌上限与手牌区右上角「当前/上限」（#193 从 MyHeroFrame 迁出）共用该值。

#### 8.2.3 固定宽高比与资源尺寸（唯一来源 · 游卡官方参数）

| 常量 | 主题位置 | **定值（官方参数）** | 依据 | 派生关系 |
|---|---|---|---|---|
| `r_h` 武将图 宽:高 | `SgsTheme.ratio.hero` | **3:4 = 0.75** | 官方 OL 竖版武将立绘 / 武将框常用比例 | `SeatUnit.H = W/r_h`；`MyHeroFrame.w = H_in·r_h`；座位求解的单位高 |
| `r_c` 手牌图 宽:高 | `SgsTheme.ratio.card` | **62:87 ≈ 0.71264** | **官方标准版卡牌 6.2cm × 8.7cm**（武将牌与游戏牌同尺寸） | `cardW = cardH·r_c` |
| `focusHero` / `focusCard` | `SgsTheme.ratio.*` | 0.30 / 0.50 | 裁剪时保住武将头部 / 卡牌居中 | 3.4 裁剪算法 |

- **他人座位卡**：`SeatUnit = W × H`，**`H = W / r_h`**；势力、昵称、勾玉、装备、判定、状态、身份下拉、距离胶囊**全部是卡内锚定叠层**，不额外增高。
- **本人武将框**：同样 `H = W / r_h`，由用户区域高度反推宽度（8.2.2）。
- **手牌**：`cardW = cardH · r_c`，`cardH` 由用户区域高度给定（8.5.1）。
- **占位框尺寸 == 图框尺寸**（3.5），无图时布局零跳动。
- ★**用户源图不要求预先裁好**：任意宽高比一律按 **3.4 的「先居中裁剪（武将焦点偏上 0.30）→ 再等比缩放」**归一化到 `r_h` / `r_c`；**不留空边**，禁止拉伸、禁止 `PreserveAspectCrop`。
- `r_h` / `r_c` / 焦点只存在于 `SgsTheme.ratio.*` 三处（3.1 / 3.8.7 主题包），QML 与 C++ 其它文件**不得另写比例**。

| 命名 / 访问 | 规定 |
|---|---|
| 武将图 | `hero_id → <base>__<pack>.png`，推荐 900×1200，路径 `resources/images/heroes/<pack>/`（1.4） |
| 卡牌图 | `code → <code>.png`，推荐 620×870，路径 `resources/images/cards/<pack>/`（1.4） |
| 统一入口 | `image://sgs/`（3.4）；QML 禁止拼 `qrc:/art` |

> ★程序规定目标比例，用户图任意比例都能被裁剪归一化，无需预先裁图。后期若要改目标比例，只改主题包的 `ratio.*`，本文所有派生尺寸自动跟随。

#### 8.2.4 他人座位 `SeatTurnStrip`（★游卡十周年官方形态）

**官方形态**：每个武将框的**图片正下方**挂一条组合区——**「出牌阶段」等阶段文字带光效（金色描边 + 呼吸高亮）**，**紧贴在倒计时条上方**；倒计时条是一条随时间收缩的横条；文字与条之间**零间距**，条与武将图之间**留一段呼吸空间**；不是把阶段文字和进度条分散到中央区或用户区。本工程按此形态实现，并保留中央区六段 `PhaseIndicator` 作为全局概览（8.6.1）。

**A. 三段结构（坐标以 `SeatUnit` 自身 `W × H` 归一化；`H = W/r_h`）**

| 段 | 归一化位置 | 绝对尺寸公式 | 1280×800 基准（W=127, H=169） | 内容 |
|---|---|---|---|---|
| ① 呼吸空间 `breathGap` | `(0, 0.72, 1, 0.025)` | `h_gap = clamp(round(0.025·H), 3, 6)`dp | 4dp | **透明**，只留白；禁止放任何控件或描边，这是「武将图片下面留的呼吸空间」 |
| ② 阶段文字 `PhaseGlowLabel` | `(0.02, 0.745, 0.96, 0.065)` | `h_text = 0.065·H`；字号 `font.calligraphy·0.8`，上限 = `h_text` | 11dp | 「**出牌阶段**」/「判定阶段」/「摸牌阶段」/「弃牌阶段」/「准备阶段」/「结束阶段」；`SKIPPED=255` 显「跳过」。★位次「N 号位」**不在这里重复**（顶部横幅已显）；达标态剩余秒数画在本行**右端**（`0.70–0.98W`），非达标态留空 —— 127dp 宽的一行放不下「阶段文字 + 号位 + 秒数」，实测会压住末字（D8-12） |
| ③ 倒计时条 `SeatTimerBar` | `(0.02, 0.81, 0.96, 0.035)` | `h_bar = clamp(round(0.035·H), 5, 7)`dp | 6dp | 随**服务端权威剩余时间**由右向左收缩；右端自绘三角游标；剩余秒数由 ② 行右端承担（官方标准，`askState` 到位后启用，C-06 / D-01） |
| 底部信息带 | `(0, 0.845, 1, 0.155)` | 见 8.2.1 | 26dp | 武将名 / 手牌数 / 勾玉（在条**下方**，不挤进呼吸空间） |

★**紧挨关系（硬约束）**：`PhaseGlowLabel` 底边 `y=0.81` **等于** `SeatTimerBar` 顶边 `y=0.81`，**间距 = 0**；`SeatTimerBar` 底边 `0.845` 与底部信息带顶边 `0.845` 也**零缝**；唯一留白是 `breathGap`（图下沿 `0.72` → 文字顶 `0.745`）。三段校验：`0.025(呼吸) + 0.065(文字) + 0.035(条) = 0.125 = 0.845 − 0.72` —— **精确闭合**。三者共用同一个 `SeatTurnStrip` Item（不是三个独立布局），保证窗口缩放时**始终紧挨、不会因 `s` 缩放而散开**。
> ★原表写文字 `0.07H`：`0.025 + 0.07 + 0.035 = 0.13H > 0.125H`，末条会压到底部信息带上沿 1dp（实测溢出 12dp，因为秒数还额外占了一行高）。故收紧到 `0.065H` 并把秒数并入文字行（D8-12）。

**B. 阶段文字光效（性能优先，零资源）**

| 层 | 实现 | 成本 |
|---|---|---|
| 字 | `Text` + `font.calligraphy`，色 `fx.gold`，`Text.style: Text.Outline` + `styleColor` 暗棕；外层再叠 1dp `fx.gold` 描边 `Rectangle` | 2 个 Item |
| 光晕 | **2 层同尺寸半透明金色 `Rectangle`**，`opacity 0.15↔0.35` 呼吸（**只在当前回合座位、且仅阶段切换后播放 2 个周期**；常驻保持静态低亮） | 2 个 Item，无 FBO |
| 入场 | 阶段切换时 `scale 1.0→1.06→1.0` + `opacity 0.85→1`，240ms，`Ease.OutQuad`；`reduceMotion` 直接终态 | 单 Item 属性动画 |
| 禁止 | `Glow` / `DropShadow` / `Blur` / `ShaderEffect` / `OpacityMask` / `Repeater` 粒子 / 位图 / 逐帧 JS / 屏幕震动（3.7.4 禁用清单） | 静态检查 V3-23 |

★全部语义色取 `SgsTheme.fx.*`（与主题包同一份 JSON，3.8.7），换肤同步生效，QML 零色值字面量。

**C. 数据源与可见性（★官方标准：他人出牌时间全场可见）**

游卡官方对局中，**当前出牌者的阶段文字与剩余思考时间对所有在场玩家可见**，不只被询问者自己看得见。本工程按此达标；数据源优先级为 `askState`（服务端权威广播）→ `askTimeMsDefault`（C-04 兜底）→ 静态满条（临时降级）。

| 座位 | 谁点亮 | 倒计时条驱动 | 精度与显示 |
|---|---|---|---|
| **当前应答复的座位（他人）** | `AskStatePush.decider_seat` → `PhaseGlowLabel` 亮金 + 2 层呼吸 + 240ms 入场；`turnSeat` / `phaseId` 作辅助 | **`askState.timeout_ms` + 本地 `QElapsedTimer` 单调钟**（V2-24），收到即起算，`remaining = max(0, timeout_ms − elapsed)`；`askState` 清空 / `AskTimeoutPush` / `EVT_ASK_ANSWERED`(19) / `EVT_TURN_CHANGE` / `EVT_PHASE_CHANGE` 时归零 | ✅ **精确**，与服务端同步，**显示「N s」**；<25% 转 `danger` 闪烁；这是**达标态** |
| **本人座位** | 同上；同时用户区 toolRow 显中文阶段（`phaseBox`）+ `PromptStrip` `CountdownBar` | 优先 `currentAsk.timeout_ms`（G-01，权威）+ 单调钟 | ✅ **精确**，显「N s」；与 Ask 浮层 `CountdownBar`、中央区 `PlayTimerBar` **同源不重复计时** |
| **非当前应答的他人座位** | 暗态：`PhaseGlowLabel` 转 `text.dim` 且无呼吸，`SeatTimerBar` 显静态暗金轨道（不收缩、不闪、不显秒数） | — | 避免 8 个座位同时跑动画（3.7.4 并发 ≤3 组） |
| **AI / 托管座位** | 仍显示（官方同样显示）；`trustee` 标记在 `StatusMarks` | 同上；AI 无连接，超时由服务端 `tick_hero_pick()` / 托管代答，UI 不本地倒计时 | 不给可点按钮 |

✅ **服务端缺陷 D-01（第 2 章已关闭）**：基线 `session.cpp::issue_ask()` 只用 `deliver_to_seat(pa.ctx.decider_seat, ...)`，`AskPush` 仅发被询问者，其他座位拿不到 Ask 起点与时长，**不符合官方标准**；主框架 `deliver_public()` / `broadcastRoom` 三重载已就绪（详见 2.7 C-06 展开）。**第 2 章已补齐脱敏 `AskStatePush`(0x1114) 广播（仅 field1..7，不含任何私有选项 / 牌 / 候选武将）、客户端 `askState` 属性、协议 MINOR `1.2` 与 Mock 同步**，主框架零改动。第 8 章只需把本节时间源绑定切到 `askState`（优先级：`askState` → `askTimeMsDefault` → 静态满条），**页面 / 控件 / 几何 / 配色零改动**。

★**隐私红线**：`AskPush` 私有信息（手牌、候选武将、`options[].card`、判定区暗牌）**永远不广播**；广播的只是"谁在应答、什么类型、还剩多久"。客户端不得从 `askState` 反推任何具体牌或身份。

**D. 降级链（★仅在权威数据不可用时降级，非达标态；数据到达自动恢复）**

1. **`askState` 不可用**（对局尚未发起 Ask / 断线重连窗口 / `timeout_ms=0` 清条后）→ 他人 `SeatTimerBar` 退为「**回合参考计时**」：`askTimeMsDefault`（C-04）为满值、单调钟递减，**不显示秒数、不编造精确剩余**；阶段文字光效与紧挨关系照常。★这是**数据缺失时的临时降级**，官方标准要求的是 C 表的精确同步态；`AskStatePush` 到达即只换一个绑定恢复，**不等服务端补丁**（D-01 已在第 2 章关闭）。
2. **C-04 属性不可用**（无 `askTimeMsDefault`）→ 恒显**静态满条**（暗金轨道 + 三角游标在右端），不收缩、不显秒数。**禁止**用 `roomInfo.play_time_sec` 冒充 `ask_time_ms_default`（插件配置 vs 房间配置，来源不同，不得混用编造）。
3. **`EVT_ASK_ANSWERED`(19) 未到达** → 条在 `AskTimeoutPush` / `EVT_TURN_CHANGE` / `EVT_PHASE_CHANGE` / `currentAsk` 清空时归零；不依赖 19 号事件（C-01 已补齐 19 码解码，此条仅为容错）。
4. **系统播报未到达** → 阶段文字由 `phaseId`（`phaseChanged` 信号，基线已落地）驱动，**不依赖** `msg_id=turn_start`（C-02 已全放行，此条仅为容错）。
5. **断线重连窗口**（`SnapshotPush` 未带 `active_ask_state`）→ 他人条显暗态，不显示秒数；重连完成或下一条 `AskStatePush` 到达即恢复。
6. `reduceMotion == true` → 光效呼吸与入场全跳过，直接终态；条仍随单调钟收缩（这是状态不是动效）。
7. 任何降级都**不得**白屏、不得让条与文字分离、不得改变 `SeatUnit` 总尺寸（8.1.4 座位坐标表零改动），且必须在界面上可区分「达标态 / 降级态」（调试角标，正式包不显）。

**E. 与其它计时/阶段控件的关系（消除全篇分叉）**

| 控件 | 位置 | 角色 | 数据源 |
|---|---|---|---|
| `SeatTurnStrip`（本小节） | **每个他人座位图下方** | ★**官方主视觉**：阶段文字 + 倒计时条紧挨 | **`askState`（C-06 权威）** / `turnSeat` / `phaseId` / `askTimeMsDefault`（C-04 兜底） |
| 中央区 `PhaseIndicator` 六段 | 8.1.1 底部 | 全局阶段概览（不是主展示） | `phaseId` |
| 中央区 `PlayTimerBar` 6dp | 8.1.1 GameInfoBar 下 | 全局出牌计时概览 | `currentAsk.timeout_ms` / `askState.timeout_ms` |
| Ask 浮层 `CountdownBar` | 浮层内 `(8,8,w-16,12)` | **仅本人**的权威 Ask 倒计时（G-01） | `currentAsk.timeout_ms` |
| 用户区 toolRow 阶段/倒计时镜像 | 8.8.1 | 本人镜像（`phaseBox` 中文阶段 + `PromptStrip` `CountdownBar`） | 同上 |

★**同源不重复计时**：时间源只有三个 —— `currentAsk.timeout_ms`（本人 Ask 权威）、`askState.timeout_ms`（他人 Ask 权威广播）、`askTimeMsDefault`（C-04，仅降级兜底）；所有条共享同一个 `QElapsedTimer` 读数，不得各自起 Timer。`askState` 到位后 `askTimeMsDefault` 自动退居兜底。

> ★**D8-18（单调读数的落地点）**：QML 侧只有 `Date.now()`（墙钟），没有 `QElapsedTimer`。故「共享同一个 `QElapsedTimer` 读数」由 C++ 单例 **`Sgs.Core` / `SgsMonotonicClock`**（`apps/sgs_qt/clock/SgsMonotonicClock.{h,cpp}`，进程启动即 `start()`）提供 `nowMs()`；`GamePage` 记 `askStartMs` / `turnStartMs` 两个**读数快照**，所有条各自减同一个 `nowMs()`，全页只保留**一个** 200ms `Timer` 推进 `askTick` 触发重算。
> 原实现用 `Date.now()` 墙钟 + 两套 200ms `Timer`（一套算 `askRemainMs`、一套递减 `askRemaining`）：前者遇 NTP 校时/改系统时间会跳变，后者两套各自计时会漂移，正好违反本节红线。判据：L1 `V8-8.3 / 8.4 / 8.5`。
> 另：`hasAsk` 必须**同时**满足 `currentAsk.seat == mySeat`（缺 `seat` 字段的旧基线按本人处理），否则他人的 Ask 会被本端当成自己的渲染；`CountdownBar` 在 `askTimedOut` 后**清条**（G-03），不留空槽。

**F. 验收**：V8-43（紧挨与呼吸空间，四档视口量测）、V8-44（达标态 / 降级态 / AI / 托管四态）、**V8-45（官方标准：他人倒计时全场精确同步 + 秒数，D-01 收口）**、**V8-46（隐私：广播不含私有选项/牌/候选武将）**、V3-23（光效零禁用手段）、V10-22（8 人局并发帧率）、V2-24 / V2-25（双端契约）。

#### 8.2.5 他人武将图 hover 详情 `HeroDetailCard`（★游卡官方标准）

**官方形态**：对局中鼠标悬停他人武将牌，弹出武将详情浮层 —— 武将立绘缩略 + 势力徽 + 武将名 + 体力上限勾玉 + **全部技能（技能名 / 类型徽章 / 中文描述全文）**，桌面端 hover 即出、移开即收；移动版长按等价。

**本工程定稿**：`HeroDetailCard.qml` 挂在 `main.qml` 根部、`z=25`（4.5.5 z-order 表，位于四区常驻控件之上、Ask 浮层之下），**纯 QML 本地浮层**；数据源全部是已落地契约，**零新增属性、零协议改动**：

| 段 | 内容 | 数据源 |
|---|---|---|
| 头部 | 武将图缩略（`image://sgs/hero/<heroId>`，无图走 3.5 浅底暗黑人形占位）+ 势力色单字徽 + 势力名 | `heroId` / `kingdomName` / `heroInfo()`（G-12） |
| 主行 | 武将中文名（`font.title` 金）+ 主公金「主」角标 + `hp/maxHp` 勾玉串 + 护甲预留位 | `heroInfo().name/lord/maxHp` / `players[].hp/maxHp` |
| 技能表 | 逐条：技能中文名 + 类型徽章（**锁定技 / 主公技 / 限定技 / 觉醒技 / 主动 / 触发**，按 `skills[].kind`）+ 中文 `desc` 全文自动换行 | `heroSkills(heroId)`（G-12：`id/name/locked/lord/kind/desc`） |
| 归属行 | 「N 号位 · 玩家昵称」+ 当前阶段小字 + 手牌张数 | `seat` / `nickname` / `phaseId` / `handCount` |

| 项 | 定稿 |
|---|---|
| 触发 | 鼠标进入**武将图区**（8.2.1 的 `(0, 0.15, 1, 0.57)`）后 `200ms` 延迟弹出，离开立即收；`SkillChip` 命中区仍只弹单技能 `SkillTooltip`，两者互不抢事件 |
| 位置 | 优先贴在座位卡**朝中央区一侧**，`gap=8dp`；靠边界时水平 / 垂直翻转；**不得进入 `stage` 禁入矩形**（4.5.5 红线 2），与 `SeatTurnStrip` 不重叠 |
| 尺寸 | `w = clamp(0.30·centerW, 220, 340)`；`h ≤ 0.46·centerH`；超出高度内部 `Flickable` 滚动（滚动条样式 3.8.5）；技能 ≤4 条全显、≥5 条滚动 |
| 样式 | `bg.panel` + `GiltFrame` 1dp `gold` + `radius.md`；技能行间 1dp `gold.dim` 分隔；类型徽章朱砂 / 金双色；全部色值走 `SgsTheme`（3.8.7 单 JSON），零位图、零 `Glow` / `Blur` / `ShaderEffect` |
| 动效 | 仅 `opacity` 120ms 淡入 + `scale 0.98→1.0`，`reduceMotion` 直接终态；不进场不位移，8 人局并发 ≤1 个浮层（3.7.4 性能红线） |
| 数据缺失 | `heroInfo()` / `heroSkills()` 返回空（数据未加载或未知武将）→ 只显武将名 + 势力 + 昵称，技能区显「技能资料暂不可用」，**不弹空白框、不报错、不编造技能**（2.5 / G-12 / G-13 同源纪律） |
| 可见性 | 只显示公开信息；不显他人具体手牌、判定区牌面、未亮明身份；身份徽按 8.3 的 `roleRevealed` 规则 |
| 复用 | 本人 `MyHeroFrame` hover 同组件（技能取 `heroSkills()` + `grantedSkills`）；`ReplayPage` 同组件；房间页等待阶段无 `heroId` 时不弹（改弹 `PlayerInfoCard`，4.5.4） |
| 触摸等价 | 后期移动端长按 `400ms` ↔ hover，松手 / 点卡外 / ESC 收起，与 11.4.2「无鼠标专属交互」一致；本期桌面端不强制 |

**★验收**：V8-47（他人 / 本人 / 回放三处 hover 详情字段齐全、技能 `desc` 中文全文、无编造、无空白框）、V8-48（位置翻转不进 `stage`、不与 `SeatTurnStrip` 重叠、8 人局 ≤1 浮层且 ≥55fps、触摸等价路径存在）。

### 8.3 身份标记（F-26）

- 本人：**恒显**自己的身份（`selfSeatInfo.role` / `roleName`）。
- 他人：仅当 `roleRevealed == true` 或已阵亡（`alive == false`）时显示；否则显示"？"（`role == 255` UNKNOWN）。
- 渲染：`RoleBadge` 自绘（主/忠/反/内 + 身份色）。

- 聊天区顶部的**身份构成条**（本局身份配比，公开信息；非逐座位身份）见 5.5.1，不参与本节的身份可见性逻辑。

### 8.4 装备区与判定区（F-27、F-28）

- 装备区：5 个固定槽（武器/防具/−1 马/+1 马/宝物），数据来自 `equipSlots`（G-06）；空槽虚线占位；武器槽额外显示攻击范围 `range`。
- 判定区：数据来自 `judgeArea`（G-05）；每张牌渲染 `JudgeMark`（自绘：`nameCn` 首字 + 类型色边框），**不用乐不思蜀图片**。
- 布局：判定区在武将框上方固定一行（最多 3 张，超出横向滚动），装备区在武将框下方或侧边，两者均**固定槽位排版**，数量变化时布局不跳动。

#### 8.4.1 用户区域装备栏 `EquipRail`（最左列，★全部文字、零图片）

- 结构：**5 个固定装备行占满整列**（★判定图标已按十周年官方最新方式移到用户区 `PromptStrip` 的 `PhaseTag` 右侧，4.5.5 / 8.6.1，本栏不再放判定区）；每行 `h = clamp(round((H_in - 5·8)/5), 24, 34)`（基准 **35**），行间距 8dp；**空槽也占位**（虚线框），数量变化不跳动。
- **每行的文本定义**（四段，自绘 `Rectangle` 边框 + `Text`，无位图）：

```
[ 槽位徽标 24×24 ][ 装备中文名（flex，超 6 字省略） ][ ♠3 / ♥K 花色点数 36 ][ 范围 N 40 ]
   单字：武/防/−/+/宝        nameCn（空槽显「—」）        suitName + rankName       仅武器槽显示
```

| 槽位下标 | `sgs::EquipSlot` | 徽标字 | 额外信息 |
|---|---|---|---|
| 0 | `WEAPON` | 武 | 右侧「范围 N」（`range`，G-14；`range==0` 不显示） |
| 1 | `ARMOR` | 防 | — |
| 2 | `HORSE_MINUS` | − | — |
| 3 | `HORSE_PLUS` | + | — |
| 4 | `TREASURE` | 宝 | — |

- 数据：`players[mySeat].equipSlots`（G-06，**长度恒 5**，元素 `{rawId, code, nameCn, type, range}`，空槽为空 `QVariantMap`）；**禁止按 `equips.length` 动态排版**。
- 花色点数用 Unicode 字体字符（♠♥♣♦，红黑着色，3.6）；类型色边框取 `SgsTheme.color.cardType.*`。
- 判定区：最多 3 枚 `JudgeMark`（`〈乐/电/兵〉〈牌名〉`），每枚 `clamp((w1-16)/3, 60, 76) × 32`，间距 6dp，超出横向滚动；数据 `judgeArea`（G-05）。

### 8.5 手牌区（F-29）

- 数据：`handCards`（`HandCardsModel`），字段 `cardId/rawId/suit/suitName/rank/rankName/type/typeName/name/nameCn/code/playable/groupId`。
- **大图**：`image://sgs/card/<code>`；**无图占位**：`CardFrame` 自绘（**官方卡牌背景 + 牌名居中靠上** + 花色点数，见 3.5 / 3.8.2）。
- 可出高亮：只用模型自带的 `playable`（由 `sgs::Query::legal_cards()` 计算）或主动调 `queryLegalCards()`；**禁止** QML 自行判断。
- 交互：单击选中 → 若该牌需要目标则调 `queryLegalTargets(cardId)` 高亮可选座位 → 再点目标 → 提交；`groupId > 0` 的转化组合必须**整组一起选中**（【丈八蛇矛】两张当杀）。
- 手牌过多时扇形/横向滚动均可，但**选中牌必须整体上浮且不被遮挡**。

#### 8.5.1 手牌区 `HandArea` 溢出布局算法（★按官方：全部可见、重叠压缩）

游卡官方桌面 / OL 的手牌**始终全部可见**，牌多时靠**层叠重叠**压缩间距，而不是把牌藏进滚动条。本实现据此定稿：优先保证"每张牌都看得见、点得到"，横向滚动仅作为极端张数的降级兜底。

- 尺寸：`629 × playH`（`playH = H_in − promptH − gap`，`PromptStrip` 显示时基准 **129**，不显示时 **216**；4.5.5）；左右各留 `fadeW = 24dp` 渐隐区，顶部留 `12dp` 供选中上浮；卡高 `cardH = clamp(round(0.78·playH), 88, 190)`（基准 **101** / 不显时 **168**）；`cardW = cardH · r_c`（`r_c=62/87` → **72** / 不显时 **120**）。
- 数据：`handCards`（`HandCardsModel`），高亮只认 `playable` / `queryLegalCards()`；`groupId>0` 整组选中（8.5 / 9.3）。
- **官方式算法**（`N = handCards.count`，`avail = handW - 2·fadeW`）：

```
maxStep = cardW + 8                      // 不重叠时的步进，基准 128
minStep = round(0.28 · cardW)            // 官方层叠的最小可见步进，基准 34
if N == 0                    → 空态文案「暂无手牌」，无 Flickable
if cardW + (N-1)·maxStep <= avail        → step = maxStep（无重叠），整组水平居中
else                                      → step = clamp((avail - cardW)/(N-1), minStep, maxStep)
                                           全部手牌可见，水平居中，z 按 index 递增（后牌压前牌）
N_max = 1 + floor((avail - cardW) / minStep)   // 连 minStep 都放不下的临界张数
if N > N_max                 → 才启用 Flickable 横向滚动 + 两端渐隐，
                              contentWidth = cardW + (N-1)·minStep
card_i.x = (avail - (cardW + (N-1)·step))/2 + i·step      // 仅不滚动时居中
```

- 基准算例（`avail = 581`、`cardW = 120`、`minStep = 34`）：**N ≤ 4 不重叠**；**N = 5…14 逐步层叠重叠**（step 115 → 35），**始终全部可见**；**N ≥ 15 才滚动**。手牌区高度恒定，不随 N 变化。
- **选中态**：整体上浮 `12dp`、`scale 1.06`、`z += 10` 并提到最上层、金边外发光（3.8.2），且**必须不被裁切**（顶部 12dp 预留即为此）；hover 同样置顶，便于在重叠牌中点选；弃牌多选态下沉 + 暗化 + 勾选角标（8.11.4）。
- 无图占位 `CardFrame` 与牌图**同尺寸**（3.5）；两端渐隐用 `LinearGradient` 自绘，禁止位图遮罩。

### 8.6 回合与阶段（F-30）

- `turnSeat` → `TurnRing` 高亮 + 该座位 `SeatTurnStrip` 点亮（8.2.4）；`phaseId` → **座位 `PhaseGlowLabel` 中文阶段名（主视觉）** + 中央区 `PhaseIndicator` 六段概览（准备/判定/摸牌/出牌/弃牌/结束，`SKIPPED=255` 显"跳过"）。
- 阶段值来自 `sgs::Phase`（`sgs/event.h`），UI 只做"值 → 中文名"映射，不做任何规则判断。

#### 8.6.1 进度条 / 阶段提醒 / 状态图标的分层归属

| 元素 | 归属层 | 位置 | 数据源 | 备注 |
|---|---|---|---|---|
| 全局六段 `PhaseIndicator` | 中央区常驻 | 8.1.1 底部条 | `phaseId`（`sgs::Phase`，6 值 + `SKIPPED=255`） | **全局阶段概览**；★官方主展示是**每个座位图下方的 `SeatTurnStrip` 阶段文字**（8.2.4）；与 8.2.4 的 `SeatTurnStrip` 并存，形成「座位主视觉 + 中央概览」 |
| 当前回合座位高亮 `TurnRing` | 座位卡外框 | `turnSeat` 对应卡 | `turnSeat` | 240ms 脉冲（3.8.3） |
| `SeatTurnStrip`（阶段文字 + 倒计时条） | 每个他人座位卡内、武将图下方 | 8.2.4 | `turnSeat` / `phaseId` / `askTimeMsDefault`（C-04） | ★**紧挨**：文字零间距贴在条上方，条与图之间留 `breathGap`；带光效；非当前回合暗态 |
| Ask 倒计时条 `CountdownBar`（**仅本人**） | 用户区 `PromptStrip` 文字行下方 | `(0, 0.38·promptH, handW, 6)`（4.5.5） | `currentAsk.timeout_ms`（G-01） | **紧贴提示文字下方**，单调钟递减；超时后清条并禁用面板（8.7 / G-03）。★与 8.2.4 的他人座位条是**两类控件**，不互相替代；中央区 `PlayTimerBar` 为全局概览，同源不重复计时 |
| 判定状态（乐不思蜀 / 闪电 / 兵粮寸断） | 座位卡内 `JudgeStrip` | 8.2.1 | `judgeArea` | 自绘中文首字 chips；**不使用位图**；结算表演由 `EventFxLayer` 在 `stage` 播（10.3.1） |
| 横置 / 翻面 / 托管 / 离线 / 逃跑 | 座位卡右缘 `StatusMarks` | 8.2.1 | `chained` 等 | 自绘；横置/翻面为机制预留（8.11.3），真实对局不判 FAIL |
| 濒死 / AOE / 奖惩 / 主公技代打 | `stage` + Ask 浮层 | 8.1.1 / 8.11.5–8.11.8 | 事件 + Ask | 临时层，不占常驻布局 |
| 合法目标高亮 | 座位卡外框 | — | `queryLegalTargets()` | 与 `DistanceTag` 一致（V8-14） |
| **回合出牌计时条 `PlayTimerBar`** | 中央区 + toolRow 镜像 | `GameInfoBar` 下细条：条身 6dp、**行高 18dp**（8.1.1 / D8-17）/ 8.8.1 | `currentAsk.timeout_ms`（G-01） | 官方对标：出牌阶段一条随剩余时间收缩的横条，<25% 转朱砂闪烁；**单调钟**驱动，与 Ask 浮层 `CountdownBar` 同源不重复计时；**非本人回合隐藏并改显「等待 X 号位操作」**（该文字占 12dp 字位，故行高取 18dp；6dp 条身贴行顶，条身高度不变）；★座位主视觉见 8.2.4 |
| **本人回合提示** | 中央区顶部横幅 + `FontFx` + 本人座位 `SeatTurnStrip` + 用户区 `PromptStrip` | 8.1.1 顶部横幅位 / 8.2.4 / 4.5.5 | `EVT_TURN_CHANGE`(1) 且 `turnSeat == mySeat`，阶段名取 `phaseId`（★**不依赖 `msg_id=turn_start`**——`decode_event` case 20 虽已全放行，权威阶段仍取 `phaseId`；`msg_id` 只供战报 / 播报消费，见 2.5 / 2.7 C-02） | ★官方对标：顶部书法横幅「**你的回合 · 出牌阶段**」金色入场（≤600ms）+ 座位 `TurnRing` 脉冲 + `PhaseGlowLabel` 点亮 + `PromptStrip` 显出（阶段色标签 + 提示文字 + 倒计时条 + 按需按钮）+ `PlayTimerBar` 启动 + `sfx_turn_self`；他人回合由**对应座位** `SeatTurnStrip` 点亮（不再只显小字） |
| **出牌提示文字（三处分工）** | 用户区 `PromptStrip`（**主展示**）+ 中央区顶部横幅 + toolRow 状态小字 | ① 手牌区上方 `(0,0,handW,0.38·promptH)`；② 8.1.1 顶部横幅位；③ 8.8.1 状态小字 | ① `phaseId` + `currentAsk.prompt` + `i18n.js::promptMap`；② `EVT_TURN_CHANGE`(1)；③ `players[mySeat]` / `currentAsk` | ① **常驻于本人 Ask 期间**：书法大字「**出牌阶段：请选择一张牌**」（阶段名带阶段色），下方紧贴倒计时条、再下方是按需出现的按钮行（4.5.5）；② 仅做**回合 / 阶段宣告**「你的回合 · 出牌阶段」，≤600ms 入场后淡出；③ 只做补充（手牌上限 / 询问摘要一句 / 非本人回合「等待 X 号位操作」），**不重复整段引导**；`promptMap` 未命中回落「请按提示操作」，不显裸 key |

### 8.7 Ask 倒计时（F-31）

- 数据源 `currentAsk.timeout_ms`（G-01）；`CountdownBar` 位于**用户区 `PromptStrip` 文字行下方**（4.5.5），用**单调钟**递减（禁 wall clock）。
- **两类计时条分开管**：① `CountdownBar`（用户区 `PromptStrip` 内）**仅**在 `currentAsk` 非空且 `currentAsk.seat == mySeat` 时显示，非本人 Ask 显示"等待 X 号位操作"；② **他人座位 `SeatTurnStrip` 的 `SeatTimerBar` 与 `currentAsk` 无关**，所有他人座位常驻（当前回合亮、非当前回合暗态），按 8.2.4 的 `askTimeMsDefault` + 单调钟驱动，**不显示秒数**。
- 二者共享同一个 `QElapsedTimer` 读数，不重复起 Timer；超时（`askTimedOut`，G-03）只清①，②由下一次 `EVT_TURN_CHANGE` / `EVT_PHASE_CHANGE` 归零。
- 超时（`askTimedOut`，G-03）→ 面板禁用 + 倒计时隐藏。

### 8.8 托管与状态标记（F-32、F-33）

- 托管：`requestToggleTrustee(bool)`（0x1204）→ `trusteeChanged`；座位显示"托管"标记（`StatusMarks`）。★与本地自动走子（无头端 AutoPlayDriver）是两条路径，GUI **不实现**本地自动走子。
- 状态标记：横置 `chained`、翻面 `flipped`、托管 `trustee`、逃跑 `fled`、离线 `online==false`、阵亡后离场 `leftAfterDeath` —— 全部自绘，可叠加。

#### 8.8.1 用户区域工具列 `toolRow`（行1，objectName `sgs.actionCol`）

★#193：原「ActionCol 最右列」改为**行1 toolRow**（装备栏/手牌区上方顶行）。只放工具与次要状态。**确定 / 取消 / 结束出牌三枚操作按钮不在此行**——按十周年官方最新方式，它们位于手牌区上方 `PromptStrip` 的按钮行、**按需出现**（4.5.5 / 8.8.2）。

| 子区 | 位置（相对 toolRow） | 尺寸 | 内容 |
|---|---|---|---|
| 托管小按钮 | `(0, 0, 64, toolH)` | 64×toolH | **托管按钮**（`dp(64)` 宽）`requestToggleTrustee(bool)`（0x1204 / G-08 已落地）；托管中显「取消托管」。★与本地 `AutoPlayDriver` 是两条路径，GUI 不实现本地自动走子（12.3 / 8.8） |
| 阶段提示 `phaseBox` | 托管右侧，弹性 | 自适应 | 当前阶段中文名（阶段色 `SgsTheme.color.phase.*`）；★**仅本人回合 / 本人有 Ask 时显示**（`visible: root.showPrompt`）；★他人座位的阶段文字 + 计时条在 8.2.4 `SeatTurnStrip`，不在本行 |
| 状态小字 | phaseBox 右侧，弹性 | 自适应 | 非本人回合「等待 X 号位操作」/ 等待开局 / 房号；`elide: Text.ElideRight`；★**整段出牌引导主展示在 `PromptStrip`（4.5.5 / 8.6.1），本行不重复**。原「设置」快捷按钮已删（与 MenuBar 重复入口，红线③） |

> ★**实施边界**：8.8.1 只定义 toolRow 的工具与补充信息落位；操作按钮组的显隐、启用条件与应答构造走 8.8.2 / 9.3，共用第 2 章已落地的 `currentAsk` 契约。第 8 章先落位、第 9 章接逻辑，控件尺寸与位置不变。

#### 8.8.2 操作按钮组（★十周年最新方式：按需出现，非常住）

三枚按钮位于 `PromptStrip` 的 `ActionButtonRow`（`(0, 0.38·promptH+6+gap, handW, 0.42·promptH)`，基准 629×32），水平居中于手牌区宽度；**依当前游戏流程只创建需要的按钮**，不用的按钮不创建、不占位、不显示禁用态。

| 流程 | 确定 | 取消 | 结束出牌 | 依据 |
|---|---|---|---|---|
| 出牌阶段空闲 `ASK_USE_CARD`(13) `prompt="play_phase"` | 选中数量校验通过时显 | 显 | **显**（四字） | 9.2 #13 / 9.3 |
| 需选牌 / 选目标的响应 Ask（杀 / 闪 / 桃 / 无懈 / 拆 / 顺等） | 显 | 显 | 不显 | 9.2 |
| 非主动技 `YES_NO` / 选项类 Ask | 显 | 显 | 不显 | 9.2 |
| 主动技询问（`YES_NO` 的 `prompt` 命中本人主动技 id） | **不显** | **不显** | 不显 | 改由技能浮条承载（8.10.2 / 9.2），不得与本行按钮重复 |
| 纯确认、观星、单按钮流程 | 显 | 不显 | 不显 | 9.2 |
| 非本人回合 / `currentAsk` 为空 | 全部不显 | 全部不显 | 全部不显 | `PromptStrip` 整体不创建 |

★**确定**：仅当前 Ask 面板存在且 `min_choose/max_choose/target_min/target_max` 数量校验通过时可点（9.3，纯数量校验）；**取消**：清空本地选择（牌 / 目标 / 选项）、**不发送**应答，`depth>0` 嵌套时只关最上层；**结束出牌**：仅 `currentAsk.type === 13` 且 `prompt="play_phase"` 时出现，点后走 `answerAsk`，不是界面回退。

**★官方按钮样式（对标 OL 互通版 / 十周年，零位图）**

| 项 | 规定 |
|---|---|
| 显隐 | ★**按需出现、非常住**；不创建即不占位，禁用不用于代替不出现（与上一代常驻三枚的方式不同） |
| 样式 | `GiltButton`（朱砂→金 `LinearGradient` + 2dp `gold` 边 + 顶部高光 + 底部内阴影）；「结束出牌」改用 `gold.bright` 描边 + 朱砂底加以区分；「取消」用 `action.secondary` 暗棕 + `gold.dim` 边 |
| 文字 | 「确定」「取消」「结束出牌」四字，`font.button` 14sp 米黄，居中；不缩写「结束出牌」 |
| 命中区 | 按下态**只改明度 / 描边，图标与文字不缩放**；`MouseArea` 命中矩形恒等于按钮矩形 |
| 状态 | hover 明度 +10%；按下明度 −8% 且**尺寸不变**；按钮尺寸 `btnW = clamp(round(0.13·handW), 64, 88)` × `btnH = 0.42·promptH`，组内间距 8dp，窗口缩放时全部由 `handW` / `promptH` 派生，禁止写死 px |
| 音频 | 出现的按钮按下时分别触发 `sfx_btn_confirm` / `sfx_btn_cancel` / `sfx_btn_end_turn`（10.5 B 组）；与动画同队列，不阻塞应答 |

> ★**实施边界**：8.8.2 定义按钮的显隐表、几何与样式；启用条件与应答构造走 9.3，共用第 2 章已落地的 `currentAsk` 契约。

### 8.9 合法目标高亮与出牌指示线（F-34、F-77）

- 选中一张可出牌后调 `queryLegalTargets(cardId)` → 返回可选座位集合 → `TargetHighlight` 只高亮这些座位，其余座位变暗/不可点。
- ★**禁止** QML 计算距离或攻击范围（属规则逻辑，且客户端无 `Engine`，算出来必然与服务端分叉）。
- **★出牌指示线 `TargetLine`（官方对标）**：选牌/选目标期间画**草稿态虚线**（朱砂 2dp），确认出牌后 `EVT_CARD_USE` 触发**实线 + 箭头**（朱砂 3dp 外层 + 古铜金 1dp 内芯），从来源座位中心以二次贝塞尔曲线指向每个目标座位中心；**多目标（南蛮/万箭/桃园/五谷/琴音类）必须分叉指向所有目标**，不是只连第一个；命中后 240ms 由箭头端向起点消散。完整参数与事件映射见 10.3.4。
- **顺手牵羊 / 过河拆桥 / 给牌**：方向为「**拿牌者 → 被拿者**」的反向箭头（10.3.1 的方向性连线归入本层统一实现），附中文文本，避免只看到计数变化。
- **濒死求桃**：每个被询问者轮到时，从该座位向濒死座位画一条金色求桃指示线（3.7.2），不显示顺序队列（8.11.5）。
- **触摸等价手势（移动端预留，本期桌面端不强制）**：桌面用「点牌 → 点目标 → 确定」；后期移动端须同时支持官方移动版的「**长按手牌拖拽至目标座位**」，`DragHandler` 落点在座位卡矩形内即等价于「选目标」，松手后仍需走同一条 `answerAsk()`（9.3），**不得新写一套规则**。本条只作为预留约束，不改变本期实现计划（11.4.2）。

### 8.10 武将技能展示区

**UI 需求**：`heroes_standard.json` 每个武将都带 `skill_defs[]`（含官方中文描述），`sgs::hero_def()` 可直接取——这是三国杀 UI 的核心信息区（玩家点武将看技能、hover 看描述、区分锁定技/主公技）。

#### 8.10.1 数据契约（G-12 补齐后）

```
heroInfo(heroId)   → { id, name, kingdom, kingdomName, male, maxHp, lord }
heroSkills(heroId) → [ { id, name, locked, lord, desc, kind } ]
```
`kind` 取值：`locked`（锁定技）/ `triggered`（触发技）/ `active`（主动技）/ `zhugong`（主公技）。

#### 8.10.2 展示形态

| 位置 | 形态 | 交互 |
|---|---|---|
| **手牌区 `PlayStrip` 右缘内嵌 `SkillRail`，从右下角起往上竖排**（4.5.5 / 8.8.1，默认常驻） | 竖排**武将技能按钮**：每枚 `SkillChip` 为金框暗棕胶囊（56×22，`radius.pill`）+ 技能中文名 + 类型角标；`skill_i` 的 `y = playH − (i+1)·(chipH+4)`，`x = handW − chipW − 4`；最多 5 枚 +「⋯」展开；★**不再放在 `MyHeroFrame` 内**（8.2.2） | 点击/悬停 → 弹出 `SkillTooltip`（技能名 + 类型徽章 + 中文 `desc` 全文，自动换行，最大宽度受限）；按钮**常驻可点**，不因"当前不能发动"隐藏 |
| └ 技能状态叠层 | 本人 `SkillChip` 上叠加：发动时金光脉冲 240ms、服务端 `YES_NO` 时朱砂呼吸圈、已用限定技置灰加**「已」单字角标**（`0.22W` 胶囊放不下「已发动」三字，同 8.10.3 的窄宽约束；**均由 Ask/事件驱动，不是 UI 自算**，纯本地态不上传、不入录像） | 点击仍可看中文 `desc` |
| 他人武将卡右缘 `SkillChip` 竖排（8.2.1） | **同样必须标记**（官方对标：他人武将的技能名在座位卡上可见）：只读胶囊 + 类型角标，不显示"能否发动" | 点击/悬停看中文 `desc`；发动时金光脉冲 + 指示线；已用限定技置灰；纯本地展示状态，不写 `state_`、不上传、不入录像 |
| 选将页 `HeroPickPanel` | 武将大图/占位 + 中文名 + 势力 + 体力 + **完整技能列表（含 desc 摘要前 40 字）** | 悬停展开全文 |
| 主公将标识 | `HeroDef.lord == true` 时武将框加金色"主"角标；选将页主公候选加"主公"徽章 | 静态 |

★**2026-11-22 主动技必须由玩家主动发动（用户实测修订）**：出牌阶段的主动技不是「一上来就弹模态框」，而是由服务端先发一个 `YES_NO`（`prompt` = 技能 id）。UI 识别到该 Ask 命中本人 `kind=="active"` 的技能后：① 对应技能胶囊高亮（朱砂呼吸圈）；② 在中央区**底部**（手牌区正上方）出现**非模态**浮条 `sgs.skillAskBar`：「可发动技能【X】（N 秒）」+「发动 / 跳过」；③ 玩家点技能胶囊或浮条「发动」才提交 `{indices:[0]}`，点「跳过」提交 `{indices:[]}`。此时**不得**同时弹出模态 AskOverlay，**不得**在用户区 `PromptStrip` 再出现一组确定 / 取消（避免"被自动触发"的错觉）；浮条超时后禁用并显示「系统代答」。非主动技的 `YES_NO` 仍走 `YesNoPanel`。

#### 8.10.3 类型视觉区分（一律自绘，无图片）

| 类型 | 视觉（他人座位卡 34dp / 本人 `SkillRail` 56dp 胶囊） |
|---|---|
| 锁定技 `locked` | 胶囊底色加深（`bg.control`）+ 左侧**实心方块** + 描边 `gold.bright` |
| 主公技 `lord` / `zhugong` | 描边 `gold`（更亮）+ 左侧**45° 金菱形** |
| 触发技 `triggered` | 常规描边 `gold.dim` + 左侧**空心圆** |
| 主动技 `active` | 常规描边 `gold.dim` + 左侧**实心三角**（表示"可发动"） |

> ★原表写「名称后加"·锁定"/"·主公"小字」：他人座位卡胶囊只有 `0.22W≈32dp`，加 3 字后缀必然整枚 elide（实测「武青龙」类行就是这么丢字的）；故**类型信息改由左侧字形承担**，类型全称在 8.2.5 hover 浮层与 `HeroDetailCard` 的类型徽章里给全（D8-14）。

**★红线**：UI **只呈现**"有哪些技能、叫什么、什么类型、描述是什么"，**不判断**"当前能不能发动"——能否发动由服务端下发的 Ask（`YES_NO` / `USE_SKILL` 的 options）决定，UI 不得自算（客户端无 `Engine`，算必错）。他人 `SkillChip` 的锚定坐标见 8.2.1；本人 `SkillRail` 的锚定坐标见 4.5.5 / 8.8.1。

**★`kind` 的取值枚举（2026-11-15 契约扩项②：确认「`limited` / `awaken` 永不产出」是数据事实，不是缺实现）**

`heroSkills(heroId)` 的 `kind` 当前**只能**取四值：`locked` / `zhugong` / `active` / `triggered`。依据（三处同源，任一处不支持就产出不来）：

| 环节 | 事实 |
|---|---|
| 规则库枚举 | `sgs/skill.h` 的 `SkillKind` 只有 `LOCKED / TRIGGERED / ACTIVE` 三个值——**没有**限定技 / 觉醒技 |
| 数据文件 | `heroes_standard.json` 的 `skill_defs[].class` 只有 `normal` / `lord`（`locked` 是独立 bool），标准包 27 名武将**无一条**限定技或觉醒技 |
| 解析口径 | `skill_db.cpp` 按 `desc` 前缀判定：`锁定技`→`locked`、`主公技`→`zhugong`、其余→`active`；`heroSkills()` 查不到行时回落 `lord→zhugong / locked→locked / 其余→triggered` |

**处置（改文档，不造值）**：`limited` / `awaken` 明确登记为**扩展包预留值**（同 10.3.6「觉醒 / 限定技」条：走同一条 `EVT_SKILL_FIRE`，只需数据侧扩展 `kind`，UI 零结构改动）。客户端 `markSkillUsed()` 与 `SkillChip.usedOnce` 的 `limited/awaken` 分支**保留但当前恒不命中**——**严禁**为了让分支有输出而伪造 `kind`，也严禁把「置灰 + 已发动角标」当成当前版本的可验收项。

#### 8.10.4 获得的技能（`grantedSkills`，G-11）

- 追加在武将原生技能之后，加"获得"前缀标记（虚线描边区分）。
- 由 `MARK_CHANGE` 事件与快照同步驱动，不手动刷新。

### 8.11 身份局 UI 元素清单

**审查方法**：以三国杀身份局官方桌面的标准界面元素为清单，逐项核对三件事——① **服务端是否有数据**（协议/引擎里有没有这个字段）；② **客户端契约是否通**（`GameClient` 有没有暴露给 QML）；③ **方案书是否已有设计**。三者全 ✅ 才算不缺失。

> 图例：✅ 齐备 / ⚠️ 需补齐（见对应 G-xx）/ ❌ 服务端无数据（UI 只能预留）

| # | 身份局 UI 元素 | ①服务端数据 | ②客户端契约 | ③方案书设计 | 说明 |
|---|---|---|---|---|---|
| 1 | 座位环布局（3–8 人自适应） | ✅ `seat_count` | ✅ `players` | ✅ 8.1 | — |
| 2 | 武将框（大图 / 占位） | ✅ `hero_id` | ✅ `heroId`+`heroName`(G-07) | ✅ 8.2 | 图走 `SgsArtProvider` |
| 3 | 血条 `hp/maxHp` | ✅ `PlayerPublicInfo` | ✅ | ✅ 8.2 | 格数按 `maxHp` 动态 |
| 4 | 护甲位 | ✅ `armor`（S10 恒 0） | ✅ | ✅ 8.2 | 仅占位，恒 0 不显数字 |
| 5 | 他人手牌**张数** | ✅ `hand_count` | ✅ | ✅ 8.2 | 不显具体牌（可见性矩阵） |
| 6 | 本人手牌区 | ✅ `PlayerSelfInfo.hand` | ✅ `handCards` | ✅ 8.5 | — |
| 7 | 装备区 5 槽 | ✅ `equips` | ⚠️ G-06 | ✅ 8.4 | 槽位由 `CardSpec::type` 推导，**无需改协议** |
| 8 | 武器攻击范围 | ✅ `CardSpec::range` | ⚠️ G-14 | ⚠️ → ✅ 8.4 | 需补模型字段 |
| 9 | 判定区（乐不思蜀/闪电） | ✅ `judge_area` | ⚠️ G-05 | ✅ 8.4 | — |
| 10 | 身份标识（主/忠/反/内/?） | ✅ `role`+`role_revealed` | ✅ | ✅ 8.3 | 阵亡/`roleRevealed` 后才显真身份 |
| 11 | **主公座位金框标识** | ✅ `lord_seat` | ✅ G-18（2.7 A 表） | 🆕 8.11.1 | `lordSeat` 已暴露，主公座位金框 |
| 12 | 当前回合指示 | ✅ `current_seat` | ✅ `turnSeat` | ✅ 8.6 | — |
| 13 | 阶段指示（6 段） | ✅ `Phase` | ✅ `phaseId` | ✅ 8.6 | `SKIPPED=255` 显"跳过" |
| 14 | Ask 倒计时条 | ✅ `timeout_ms`（G-01 已在基线落地） | ✅ `currentAsk.timeout_ms` | ✅ 8.7 + 8.2.4 他人座位条 | 单调钟驱动；F-31 的「未带 timeout」旧注明已废止 |
| 15 | **距离显示（我↔各座位）** | ✅ `Query::distance` | ⚠️ **G-16** | 8.11.2 | **身份局核心，必做** |
| 16 | **攻击范围显示** | ✅ `Query::attack_range` | ⚠️ **G-16** | 🆕 8.11.2 | 同上 |
| 17 | 横置标记（铁索连环） | ✅ `chained`（协议+镜像都有） | ✅ | 🆕 8.11.3 | ❗**服务端无置位产生点**（铁索连环卡未实现）→ UI 只做**预留**，不验收 |
| 18 | 翻面标记 | ✅ `flipped` | ✅ | 🆕 8.11.3 | ❗**同样无产生点**（`flipped = true` 全仓零出现）→ 预留 |
| 19 | 状态标记（托管/离线/逃跑/阵亡离场） | ✅ `trustee/online/fled/left_after_death` | ✅ | ✅ 8.8 | — |
| 20 | **手牌上限 · 需弃 N 张** | ✅（引擎算，只下发 `min_choose`） | ⚠️ **G-17** | 🆕 8.11.4 | 弃牌阶段必显 |
| 21 | **濒死求桃状态** | ✅ `dying_` + `RESPOND_TAO_*` | ✅（Ask 可达） | 🆕 8.11.5 | "X 号位濒死，向 Y 求桃" |
| 22 | **AOE 群体结算进度** | ✅ `target_all_others`（南蛮/万箭/桃园/五谷） | ✅（依次 Ask） | 8.11.6 | 依次询问多座位的进度表现 |
| 23 | **主公技代打提示** | ✅ `try_lord_call`（【激将】【护驾】） | ⚠️ **G-19** | 🆕 8.11.7 | 需模板化文案 |
| 24 | 奖惩提示（反贼死→摸3/主公杀忠→弃光） | ✅ `EVT_CARD_MOVE` `reason=punish` | ✅ | 🆕 8.11.8 | 只需文案映射进 `i18n.js` |
| 25 | 技能区 + 中文描述 | ✅ `HeroDef::skills{name,locked,lord,desc}` | ⚠️ G-12 | ✅ 8.10 | — |
| 26 | 自己的标记 / 已获得技能 | ✅ `marks`/`granted_skills` | ⚠️ G-11 | ✅ 8.10.4 | — |
| 27 | 牌堆 / 弃牌堆计数 | ❌ **协议未下发** | ❌ | 🆕 8.11.9 | **服务端无牌堆数字** → UI 不显示计数（或显示"?"） |
| 28 | 摸牌表演（牌背飞行） | ✅ `CardMoveEvt.cards`（仅 owner 可见） | ✅ | ✅ 10.3 | 牌背**自绘** |
| 29 | 中央表演区（出牌/判定/技能） | ✅ 各 `EVT_*` | ✅ | ✅ 10.3 | — |
| 30 | 战报日志 | ❌ **`GameLogPush` 零发送点** | ✅（链路通）；⚠️ `EVT_MESSAGE` 其余 `msg_id` 被丢弃（C-02） | ✅ 10.2（方案 B 本地生成） | 本地生成不依赖 `GameLogPush`；补 C-02 后系统播报可直接入框 |
| 31 | 卡牌 tooltip（中文描述） | ✅（G-13 后可达） | ⚠️ G-13 | ✅ 8.x | — |
| 32 | 结算面板（胜负/身份/积分） | ✅ `GameOverPush` | ✅ | ✅ 11.1 | — |
| 33 | 托管按钮 | ✅ `SetTrusteeReq` | ⚠️ G-08 | ✅ 8.8 | — |
| 34 | 聊天 / 系统消息 | ✅ | ✅ | ✅ 5.5 | — |
| 35 | **开局身份揭晓**（本人身份翻牌 + 主公亮明 + 胜利条件） | ✅ `GameStartPush.self.self_role` / `lord_seat` / `role_revealed` | ✅ `selfSeatInfo` / `lordSeat`（G-18） | ✅ 10.3.1 开局揭晓 + `GamePage` | 在 `GameStartPush` 之后呈现；选将页只显「身份分配中…」 |
| 36 | **选将浮层 `HeroPickDialog` + 座位占位** | ✅ `ASK_HERO_PICK` + `hero_pick_pending_` + 提前的 `GameStartPush` | ✅ `currentAsk`（G-01/02，field 13 候选与 field 14–17 身份/主公已选） | ✅ 4.5.8 / 9.2 | ★`inGame=true` 后由 `GamePage` 内浮层承载（`HeroPickPage` 仅旧服务端兜底）；`heroPickDone` 为客户端本地属性；**零新增消息号** |
| 37 | **官方出牌指示线 `TargetLine`**（含多目标分叉、拿牌反向、求桃线） | ✅ `CardUseEvt.targets[]` / `CardMoveEvt.reason` | ✅ | 🆕 8.9 / 10.3.4 | 样式参数、草稿/确认两态与多目标分叉见 10.3.4 |
| 38 | **回合出牌计时条 / 本人回合横幅** | ✅ `timeout_ms` / `turn_start` | ✅（G-01） | 🆕 8.6.1 / 3.8.5 | 出牌计时条与本人回合横幅定义见 8.6.1 / 3.8.5 |
| 39 | **濒死求桃五步动画**（暗红渐晕→求桃字→金色求桃线→桃飞入→回血/阵亡） | ✅ `EVT_DYING` + `RESPOND_TAO_*` | ✅ | 🆕 3.7.2 / 10.3.1 | 五步序列定义见 3.7.2 / 10.3.1 |
| 40 | **杀/闪/桃/酒/无懈/丈八/八卦/阵亡/判定/AOE 专属动画** | ✅ 各 `EVT_*` | ✅ | 🆕 3.7.2 / 3.7.3 / 10.3.4 | 逐牌类动画矩阵见 10.3.4 B 表 |
| 41 | **官方操作按钮组（常驻 / 分离 / 防误触 / 金朱砂）** | ✅ `currentAsk` | ✅ | 🆕 8.8.1 / 3.8.5 | 常驻、两组分离、防误触、金朱砂样式见 8.8.1 |
| 42 | **断线宽限 / 逃跑倒计时提示** | ✅ `flee_deadline_ms`（`session.cpp:1191-1206`）+ `RoomTimerPush.kind=offline`（**S-14 / D-02**） | ✅ 广播下发剩余毫秒 | 🆕 8.8 / 6.3.2 | 座位显「重连中 N s」+ 朱砂描边，与等待页掉线宽限同源；归零按 6.3.2 由框架 `prepare_disconnect_grace_sec` 自动移除座位并转移房主，房间继续等待；托管 `trustee` 与 `fled` 标记已有（#19） |
| 43 | **中央处理区牌位生命周期**（入区 / 结算中 / 响应牌并入 / 变暗 / 淡出进弃牌堆） | ✅ `CardArea::PROCESSING` + `flush_processing` + `CardUseEnd` | ✅ `eventPushed`（现有 8 字段） | 🆕 10.3.5 | 纯 QML 本地 `StageModel`，零 C++ / 零协议改动 |
| 44 | **拼点界面**（后续扩展包） | ⚠️ 服务端无产生点 | ✅ `PindianEvt` 已编码 / `ASK_PLAY_CARD_PINDIAN`(15) | 🆕 10.3.6 | `AskCardPanel` + `PindianFx.qml` 预留，服务端补即生效（S-3） |
| 45 | **技能 / 觉醒 / 限定技动画分级** | ✅ `EVT_SKILL_FIRE`(12)（`engine.cpp:3111`） | ✅ `SkillFireEvt` + `heroSkills().kind` | 🆕 10.3.6 / 3.7.2 | 锁定 / 主公 / 触发 / 主动已可验收；觉醒 / 限定按 `kind` 自动生效 |
| 46 | **过河拆桥选牌界面**（暗牌 / 明牌区分） | ✅ `trick.cpp:163-185` 二次 `ASK_CHOOSE_CARD` | ✅ `options[].card` + `actor` | 🆕 10.3.6 / 9.2 | 手牌显牌背+序号、装备/判定区显明牌 |
| 47 | **他人座位 `SeatTurnStrip`**（阶段文字光效紧贴倒计时条上方、条在图下留呼吸空间） | ✅ `askState`（C-06 / D-01 已落地，**官方标准**）/ `turnSeat` / `phaseId` | ✅ `AskStatePush`(0x1114) 脱敏广播已就绪；`askTimeMsDefault`（C-04）为兜底 | 🆕 8.2.4 / 8.6.1 / 14.7 S-9 | 第 8 章把绑定切到 `askState` 即精确收缩 + 显秒数；紧挨关系与呼吸空间不受影响 |

**47 项**中，6 项为表现层文案 / 字段绑定项（#15/16 距离与攻击范围、#20 手牌上限、#21 濒死求桃、#22 AOE 结算进度、#23 主公技代打、#24 奖惩提示；不改 C++ 契约）；2 项服务端无数据（#27 牌堆计数、#30 战报）按降级方案处理；2 项机制预留（#17 横置、#18 翻面）；#42 断线宽限剩余时间由 **S-14 / D-02** 的 `kind=offline` 广播下发；✅ **#47 他人座位计时条的服务端缺陷 D-01 已在第 2 章关闭**（2.7 C-06 / 14.7 S-9：`AskStatePush` 0x1114 脱敏广播 + 双端 `askState` + 协议 `1.2`），第 8 章只需切绑定到达标态、不再有临时降级。★**事件源前置已消除**：#21/#22/#24/#30/#45/#46 等依赖 `EVT_DYING`(8) / `EVT_JUDGE`(10) / `EVT_ASK_ANSWERED`(19) / `EVT_CARD_SHOWN`(18) 的项，所需的 **2.7 C-01/C-02** 已在第 2 章补齐（`decode_event` 21 码全放行、`msg_id` 全放行），动画 / 战报写完即可触发。★#35–#41 为**表现层**项，全部零位图、全部由 `EVT_*` / `currentAsk` 驱动，不改任何规则与协议。

---

#### 8.11.1 主公标识

- 主公座位（`lordSeat`，G-18）：武将框描**金色双线** + 左上角"主"字金徽；其他座位无。
- 主公血量上限 +1（`apply_start_modifiers`，`identity_rules.cpp:143`）→ 血条格数自然多一格，UI 无需特殊处理。
- 身份恒显（主公身份对所有人公开）→ `roleRevealed` 开局即 true，走 8.3 的通用逻辑。

#### 8.11.2 距离与攻击范围指示器（★核心新增）

- **本人视角**：座位环上，从本人到每个其他座位显示一个**距离数字胶囊**（`DistanceTag`），数字取自 `distanceTo(mySeat, seat)`；同时在自己武将框下方显示**攻击范围** `attackRangeOf(mySeat)`（形如"范围 3"）。
- **可打击判定可视化**：距离 ≤ 攻击范围的座位，胶囊用**高亮色**；超出范围用**暗色**。★这只是把 `queryLegalTargets()` 的结果**换个角度再呈现一遍**，**不是新规则**——二者必须一致（验收 V8-14）。
- **马匹影响**：−1 马（我算别人 −1）与 +1 马（别人算我 +1）是**有向**的（`query.cpp:30` 注释明确禁止用无向值表达）→ 距离胶囊在"我→他"方向计算即可；装备区需标出 −1/+1 马槽位（G-06 的 5 槽已覆盖）。
- **不显示**：他人之间的距离（会泄露信息且 champ 意义不大），只在本人 Ask 需要选目标时临时高亮。

#### 8.11.3 横置（铁索连环）与翻面（★机制预留）

- `sgs_core` 中 `chained` 的**置位产生点为 0**——全仓检索 `chained = true` 无结果，只有连环**传导**（`engine.cpp:3424` 读取并重置）与镜像同步（`game_state.cpp:297`）；`flipped = true` 同样零产生点。根因：**【铁索连环】卡牌未实现**（`cards_standard.json` 的 32 个 code 中不含 TIESUO），翻面类技能也未实现。
- **UI 处理**：`StatusMarks` 组件**照常实现**横置/翻面的自绘标记（数据字段已在模型里），但：
  - 验收上**不要求真实对局触发**；
  - Mock 中构造 `chained=true`/`flipped=true` 验证渲染正确（V8-15）；
  - 登记为**服务端待办**（S10.x 补【铁索连环】与翻面技能后自动生效，UI 零改动）。

#### 8.11.4 弃牌阶段：手牌上限与需弃张数

- 触发：`ASK_DISCARD`（`prompt="discard_phase"`），`min_choose == max_choose == over`。
- 面板顶部常驻一行：**"手牌上限 N · 需弃 M 张（已选 k/M）"**，其中 `M = min_choose`、`N = handLimitOf(mySeat)`（G-17 已落地，**权威值**）；手牌区右上角「当前/上限」同源（#193，4.5.5）。★弃牌上限只认 `handLimitOf`，不做本地推导。
- 未选满 M 张时"确认"按钮禁用（纯数量校验，非规则判断）。
- 手牌区在弃牌态进入**多选模式**：选中牌下沉 + 暗化 + 右上角勾选角标。

#### 8.11.5 濒死与求桃

- 触发：`RESPOND_TAO_SELF`（本人濒死）/ `RESPOND_TAO_OTHER`（他人濒死）。
- 视觉：濒死座位描边**暗红呼吸** + 全屏边缘红色渐晕（低强度，不遮挡手牌）；中央区文本"**X 号位濒死，求桃**"。
- 求桃顺序（服务端 `dying_.order = ccw_order(d, anchor)`，逆时针）：**服务端不下发顺序表**，UI 因此**不显示"接下来轮到谁"**，只显示当前被询问者；这点必须在验收中明确（避免开发时误以为要画顺序队列）。
- 无论成功与否，最终由 `EVT_DEATH`（阵亡，亮身份）或 `EVT_RECOVER`（回血）收尾。

#### 8.11.6 AOE 群体结算进度（★新增）

- 场景：【南蛮入侵】【万箭齐发】【桃园结义】【五谷丰登】——`CardEffect::target_all_others = true`，服务端**按座位序逐个**向每个目标发响应 Ask。
- **必须表现**：中央区显示一张"结算队列"条 —— 本次 AOE 的卡牌名 + 所有目标座位头像位，逐个标记为「等待中 / 已响应（出【杀】/【闪】）/ 未响应（受伤）」，当前被询问者高亮脉冲。
- **UI 需求**：这类牌在身份局高频出现，若只显示单次 Ask 面板，玩家**看不出这是一张群体牌、也不知道还有几个人没轮到**，会误以为界面卡住或漏了自己的回合。
- 数据：无需新增协议——用 `CardUseEvt.targets[]`（`targets` 上限 8）作为队列全集，用连续的 `EVT_ASK_ANSWERED`（`decider_seat`）逐个推进状态。
- **★卡名来源（2026-11-15 契约扩项①）**：队列条本应显示**这张牌的中文名**。`CardUseEvt` 一直带 `card` raw（`em["card"]`），但客户端此前只有「这张牌还在自己手上」时才拿得到名字（`resolveStageCard()` 只扫 `handCards`），所以只能写死「群体锦囊」四个字。现补 `Q_INVOKABLE QString cardName(quint32 raw)`（数据源唯一为 `sgs::card_spec()`，与引擎判定同一张表），队列条按 `em.card` 取名；**查不到（未部署该牌包 / `raw==0`）才回落通用文案「群体锦囊」**，仍然不编造具体牌名。
- 落位：`qml/fx/AoeFx.qml`。

#### 8.11.7 主公技代打提示

- 场景：【激将】（刘备，蜀）、【护驾】（曹操，魏）——`try_lord_call()` 在响应窗口前逐个询问同势力角色是否代为出【杀】/【闪】。
- 表现为 `YES_NO` 面板，文案必须模板化（G-19）：**"是否响应 X 号位（主公）的【激将】，代为使用一张【杀】？"**
- 构成要素：`currentAsk.prompt`（技能 id → 中文）+ `currentAsk.actor`（主公座位）+ 所需牌名（`need_name` → 由 prompt 映射表带出）。
- 落位：复用 `YesNoPanel`，由 `i18n.js` 提供带占位的模板。

#### 8.11.8 奖惩提示（文案层）

- 反贼阵亡 → 击杀者摸 3 张（`engine.cpp:1034-1036`）；主公杀死忠臣 → 主公弃置所有手牌与装备（`engine.cpp:1037-1049`，`reason="punish"`）。
- 表现：走 `EVT_CARD_MOVE`，`reason` 分别为 `draw` / `punish` → **`i18n.js` 必须登记 `punish` → "弃置所有牌（惩罚）"**。
- 阵亡侧同时走 `EVT_DEATH`（亮身份）→ 两步连播：先"X 号位阵亡，身份为反贼"，再"Y 号位摸 3 张牌"。
- **★`punish` 的消费方（2026-11-15 契约扩项③）**：`reasonMap["punish"]` 此前**零消费方**——服务端 `GameSession::send_game_log_push()` 至今**零调用点**（只有编码器），出牌记录框在真机上恒为「暂无战报」，玩家完全看不到「为什么自己掉了全部牌」。现按 10.2 方案 B 由客户端本地补一行战报：`GamePage.onGameEvent` 收到 `code==3 && reason=="punish"` 时写一行（文案取自 `i18n.js` 的 `battleMap`，**唯一出处，不得在 QML/C++ 内联中文**）。★`punish` 是**逐张派发**的（N 张牌 = N 条 `CARD_MOVE`），必须用闸门把同一批折叠成一行（进入 punish 打开、遇到任何非 punish 事件关闭），否则会刷屏。`ChatListModel::appendBattleLog()` 为此开放为 `Q_INVOKABLE`。

#### 8.11.9 牌堆与弃牌堆统计

| 信息 | 当前架构是否支持展示 | 依据 |
|---|---|---|
| **第几轮** | ✅ **支持，已实现** | `evt=20`（`MessageEvt{msg_id="round_start"}`）的 `evt.value` 即服务端权威 `round_no`（`engine.cpp:365/1456`）；`GameClient::decode_event` case 20 已落地。牌局信息条左侧显「**第 N 轮**」，`inGame` 变 true 时初始化为 1，快照不下发轮次则保留本地最后一次事件值 |
| 当前阶段 / 模式 / 人数 / 出牌时长 | ✅ 支持 | `phaseId` / `roomInfo.mode_id` / `seat_count` / `play_time_sec` |
| 本次摸 / 弃 N 张 | ✅ 支持 | `CardMoveEvt.count` / `cards[]`，在 `stage` 演「摸 2 张」「弃 3 张」（10.3.1 / 10.3.5） |
| **牌堆剩余 / 弃牌堆剩余** | ⚠️ **UI 架构支持，数据契约不支持** | 信息条位置、主题令牌、绑定点**都已就绪**；但 `GameStartPush` / `SeatStatePush` / `SnapshotPush` / 所有 `EVT_*` **均无总量字段**，`CardMoveEvt` 只有 `count`（本次移动张数）。客户端 `sgs_apply_game_start`（`game_client.cpp:511`）注释明确「协议不下发 current_seat/phase/round，保留本地镜像值」，本地 `deck_pile` 无法权威重建 |

**牌堆统计口径**：牌堆会因【观星】重排、五谷丰登、洗牌回收（`reason=reshuffle`）、牌包扩展而变化；本地累加必然与服务端分叉，且**断线重连后全错**。官方 UI 能显示剩余张数是因为服务端权威下发，本工程当前没有该字段。

**服务端补一个字段即可，UI 零改动（登记 S-4）**：

| 路径 | 改动 | 客户端 |
|---|---|---|
| 推荐 | `GameStartPush` 增 `deck_total`（新字段号）+ 每次 `EVT_CARD_MOVE` payload 增 `deck_remain` / `discard_count` | `GameClient` 增 `Q_PROPERTY(int deckRemain ...)` / `discardCount`（**契约只增不改**，属 S10.x 补充项，按 2.4 纪律登记即可）；QML 把信息条的 `—` 换成该属性绑定 |
| 备选 | 新增一条 `EVT_DECK_INFO` 事件码 | 同上，另加一条 `FxRegistry` 映射 |

★两种路径下**页面结构、控件、几何、主题、动画全部零改动**，只换一个绑定；`8.11` 核对表 #27 的降级方案与 V8-21 判据届时同步更新。

**UI 处理（强制，当前版本）**：**不得凭空造一个"牌堆剩余"数字**；牌堆位显示自绘牌背 + `—`（或 `?`）；中央区只演本次移动张数，不写总量；牌局信息条保留「第 N 轮」与阶段/模式/人数/时长四项。

> ★10.3.1 / 10.3.5 与本节同口径：只演本次摸 / 弃 N 张与处理区牌位生命周期，**不写总量**。

---

### 8.12 验收步骤

| 编号 | 验收项 | 方法 | 通过判据 | 自动/人工 |
|---|---|---|---|---|
| V8-1 | 人数自适应 | 见本节 | 3/4/5/6/7/8 人各一局，座位环布局正确、无重叠、无越界；1v1（2 人）与 4 人（欢乐成双）用 Mock 数据预演同样正确 | 自动+人工 |
| V8-2 | 武将框 | 见本节 | 有图显图、无图按 3.5 显示浅底暗黑人形占位；5 血武将血条 5 格、3 血 3 格；势力色与 `kingdom` 一致 | 自动+人工 |
| V8-3 | 身份可见性 | 见本节 | 本人恒显；他人未亮显"？"；阵亡或 `roleRevealed` 后显真身份；**不得**出现他人未亮身份被提前显示 | 自动+人工 |
| V8-4 | 装备/判定 | 见本节 | 装备到对应槽（武器/防具/±1 马/宝物）位置正确；乐不思蜀/闪电在判定区显示自绘图标；空槽占位不跳动 | 自动+人工 |
| V8-5 | 手牌 | 见本节 | 大图/占位两种形态均可；`playable` 高亮与 `queryLegalCards()` 结果一致；点不可出的牌不进入目标选择 | 自动+人工 |
| V8-6 | 目标高亮 | 见本节 | 选【杀】后高亮集合 == `queryLegalTargets()` 返回值；点非高亮座位无效 | 自动+人工 |
| V8-7 | 多牌转化 | 见本节 | 装备【丈八蛇矛】时 `groupId>0` 的两张牌必须整组选中才可提交 | 自动+人工 |
| V8-8 | 倒计时（Ask 浮层） | 见本节 | `CountdownBar` 从 `currentAsk.timeout_ms` 单调递减到 0；超时后面板禁用；**Ask 浮层**仅本人显示（他人座位的 `SeatTimerBar` 是另一类控件，见 8.2.4 / V8-43…46） | 自动+人工 |
| V8-9 | 托管 | 见本节 | 开关托管收到 `trusteeChanged`，座位标记同步；多次切换状态一致 | 自动+人工 |
| V8-10 | 状态标记 | 见本节 | 横置/翻面/托管/离线/逃跑五种标记在真实对局中均出现过且渲染正确（可借 `debug_tools` 构造） | 自动+人工 |
| V8-11 | 技能区（8.10） | 选刘备/诸葛亮/华雄等，检查武将框侧技能条与选将页 | 技能中文名、类型徽章（锁定/主公/触发/主动）、中文 `desc` 全文均与 `heroes_standard.json` 的 `skill_defs` 一致 | 自动+人工 |
| V8-12 | 技能区不越权（红线） | 人工审查 QML + 对局核对 | 界面**不显示**"技能是否可发动"的自行判断；可发动提示**只能**来自服务端 Ask | 自动+人工 |
| V8-13 | 未知势力/武将兜底 | Mock 注入 `kingdom=5`（DEMON，proto 只定义 0–3）与未知 `hero_id` | 显示"?"与占位名，不崩溃、不错位（★实测 `sgs::Kingdom` 有 6 值而 proto `enum Kingdom` 只定义 4 值，属双端不一致隐患） | 自动+人工 |
| V8-14 | 距离与攻击范围（8.11.2） | 装备【青龙偃月刀】（range 3）与 −1/+1 马，逐个座位核对 | `distanceTo` 与 `attackRangeOf` 数字与服务端 `Query` 一致；距离 ≤ 范围的座位高亮 == `queryLegalTargets()` 结果（**二者不一致即 FAIL**） | 自动+人工 |
| V8-15 | 横置/翻面预留（8.11.3） | Mock 构造 `chained=true` / `flipped=true` | 自绘标记正确渲染；真实对局中不出现（服务端无产生点，**不判 FAIL**） | 自动+人工 |
| V8-16 | 弃牌阶段上限（8.11.4） | 构造手牌超出上限的弃牌阶段 | 面板显示"手牌上限 N · 需弃 M 张"；未选满时确认禁用；弃完手牌数 == 上限 | 自动+人工 |
| V8-17 | 濒死求桃（8.11.5） | 构造一次濒死（借 `debug_tools`） | 濒死座位暗红呼吸 + "X 号位濒死，求桃"；**不显示**求桃顺序队列（服务端不下发） | 自动+人工 |
| V8-18 | AOE 结算进度（8.11.6） | 打出【南蛮入侵】/【万箭齐发】 | 中央区出现结算队列条，逐个座位标记 等待/已响应/受伤；玩家能看出"还有几个人没轮到" | 自动+人工 |
| V8-19 | 主公技代打（8.11.7） | 主公为刘备，另一蜀将响应【激将】 | 面板显示完整中文句"是否响应 X 号位（主公）的【激将】，代为使用一张【杀】？"，**不得只显示 `jijiang`** | 自动+人工 |
| V8-20 | 奖惩文案（8.11.8） | 构造反贼阵亡 / 主公杀忠臣 | 分别出现"摸 3 张牌"与"弃置所有牌（惩罚）"的中文提示，且紧随阵亡亮身份之后 | 自动+人工 |
| V8-21 | 牌堆计数不造假（8.11.9） | 人工审查 + 整局核对 | 信息条显「第 N 轮」（`evt.evt=20` 的 `round_no`）；界面**无**牌堆/弃牌堆剩余总数（显示 `—` 或牌背 `?`）；**不得**由本地累加得出；10.3.1 只演本次摸 / 弃 N 张 | 自动+人工 |
| V8-22 | 图片白名单（3.6） | 静态检查 `resources/images/` | 只有 **2 类**：武将图 `heroes/**`、手牌图 `cards/**`（**牌背已改自绘，不得出现 `card_back.png`**）；其它任何位图（含特效图、图标、纹理）命中即 FAIL | 自动+人工 |
| V8-23 | 3–8 人座位布局 | Mock 注入 3/4/5/6/7/8 人，导出各座位矩形 | 与 8.1.4 基准表一致（±1dp）；无重叠、无越界、**均不与 `stage` 相交**；不是一行排列；`seatW` 由 8.1.3 算法运行时算出 | 自动 |
| V8-24 | 座位号→槽位 | 逐个改 `mySeat`，导出座位号与槽位 | `(seat-mySeat+N)%N` 映射正确；空位仍占槽位且显占位框；人数变化布局不跳动 | 自动 |
| V8-25 | 武将卡内部控件 | 8 人满员 + 5 血武将 + 满装备 + 判定区 3 张 + 全状态标记 | 势力 / 位次汉字 / 昵称 / 身份下拉 / 勾玉按 `maxHp` 动态 / 装备 5 行文字 / 判定 chips / 距离胶囊全部按 8.2.1、8.2.2 归位，无重叠、无截断 | 人工 |
| V8-26 | 用户区域内部 | 手牌 0/4/11/12/20 张 + 装备满槽 + 5 技能 | 行2 三列宽度符合 4.5.5（★#193 两行布局）；手牌按 8.5.1 分段（≤4 不重叠 / 5–11 重叠 / ≥12 滚动）；选中牌上浮 12dp 不被裁切；装备每行四段文本齐全；确定/取消/结束启用条件符合 8.8.1 | 自动+人工 |
| V8-27 | 中央表演区不被遮挡 | 8 人满员 + 手牌 20 张 + Ask 弹出 + AOE 队列四态叠加 | `stage` 常驻可见；Ask 收起后立即完整可见；压暗遮罩不覆盖用户区/聊天区 | 人工 |
| V8-28 | 身份构成条 | 3…8 人各一局 | 标签数量 == `seat_count`，内容与总体方案书 7.5 配比表一致（8 人：`主 忠 忠 内 反 反 反 反`）；**不出现逐座位身份**；窄屏自动缩到 20dp | 自动+人工 |
| V8-29 | 比例与占位 | 换用不同比例的外部皮肤图、清空 `resources/images/` | 图不拉伸不裁切；占位框与图框同尺寸；改 `r_h/r_c` 后 8.1 / 8.2 派生尺寸自动跟随（8.2.3） | 人工 |
| V8-30 | 布局契约核对 | 静态比对附录 A / `game_client.h` / 框架 `chat_engine.cpp` | A.6 表每一项与源码一致；A-01/02/03、C-01 已登记；身份推测下拉为纯本地状态、不写 `state_`、不上传、不入录像 | 自动+审查 |
| V8-31 | 回放一致性 | 用 `ReplayPage` 回放一局 | 复用同一四区与座位组件，画面与实时对局一致；不显示 Ask 面板与身份推测标注（12.1 / 8.2.1） | 人工 |
| V8-32 | **官方参数一致性** | 3…8 人逐档核对分区形态、座次、势力色、卡牌比例、手牌排布 | 分区按 8.1.2 表（3 人顶2；4–6 人顶1–3+左右各1；7/8 人顶2–3+左右各2），座次「2 号右下 → 8 号左下」；3–8 人 `seatW` 一致（官方牌尺寸不随人数变）；势力色魏蓝蜀红吴绿群黄灰（3.8.1）；`r_c=62:87`；手牌 ≤14 张全部可见、≥15 才滚动（8.5.1） | 自动+人工 |
| V8-33 | **身份揭晓与选将页** | 普通场 + PVE 各一局，主公/忠/反/内四种身份 | 4.5.8 全部元素齐备；候选卡中文名/势力/勾玉/技能 desc 正确；AI 座位占位且无可点按钮；回传下标 == 服务端选中 | 自动+人工 |
| V8-34 | **官方操作按钮组（十周年最新方式）** | 逐态检查显隐表 5 类流程，四档视口量测 | ★**按需出现、非常住**：出牌阶段空闲显确定/取消/结束出牌，响应与 YES_NO 只显确定/取消，纯确认只显确定，非本人回合三枚全不创建；不用的按钮不占位；按钮位于用户区 `PromptStrip` 文字行 → 倒计时条 → 按钮行的第三行，水平居中于手牌区宽度；按下图标不缩放、边缘点击有效；金/朱砂 `GiltButton` 样式；四字「结束出牌」；提示文字中文 `promptMap`、零裸 key；倒计时条紧贴文字下方 6dp | 人工 |
| V8-35 | **出牌指示线** | 【杀】单目标、【南蛮入侵】多目标、【顺手牵羊】反向、【濒死求桃】金色线 | 单目标一条、多目标**分叉指向全部目标**、拿牌方向为拿牌者→被拿者、求桃线指向濒死座位；草稿虚线→确认实线→240ms 消散；不吃鼠标 | 自动+人工 |
| V8-36 | **回合提示与出牌计时条** | 本人回合 / 他人回合 / 非 Ask 空档 | 本人回合大横幅 + `TurnRing` + 按钮转可用 + `PlayTimerBar` 启动；**他人回合由对应座位 `SeatTurnStrip` 点亮（阶段文字光效 + 权威倒计时条），不再只显小字**；计时条随权威 `timeout_ms` 收缩、<25% 转朱砂、单调钟 | 自动+人工 |
| V8-37 | **濒死求桃动画** | 构造一次濒死并成功求桃 / 一次全员放弃 | 五步序列完整（暗红渐晕→求桃字→金色求桃线→桃飞入+回血 / 桃形碎裂→阵亡）；不显示求桃顺序队列；不阻塞其他玩家操作 | 自动+人工 |
| V8-38 | **勾玉 / 手牌数 / 他人技能标记** | 5 血与 3 血武将、主公、装武器、他人发动技能 | 勾玉为朱红水滴形非方块、格数按 `maxHp`、主公金框；他人手牌数为牌堆图标+数字且只显张数；本人「当前/上限」超限转 danger；他人技能 chip 常驻、发动时金光脉冲、已用限定技置灰 | 人工 |
| V8-39 | **处理区牌位五态** | 打出【杀】→ 对方出【闪】→ 结算完成 → 进弃牌堆；再测 AOE 多牌、改判、无懈 | `ENTER` 平移飞入+金边 → `ACTIVE` 呼吸 → `RESPONSE` 并排 → `RESOLVED` 变暗下沉 8dp → `DISCARD` 向弃牌堆淡出；回合切换强制清空；`reduceMotion` 跳终态；全程零位图、不阻塞 Ask | 自动+人工 |
| V8-40 | **技能 / 大招动画分级** | 触发锁定技、主公技、触发技、主动技各一次 | `EVT_SKILL_FIRE` 均播中文技能名 + 指示线 + `costs[]`；锁定=银白「锁定」、主公=金「主公」；不自行判断能否发动（8.10 红线） | 自动+人工 |
| V8-41 | **牌堆统计不造假** | 整局核对信息条 + 人为构造断线重连 | 「第 N 轮」走 `evt.value`；牌堆/弃牌堆显 `—` 且无本地累加；信息条预留 `deckRemain` 绑定点（静态审查确认） | 自动+审查 |
| V8-42 | 动画不阻塞 / 不残留 | 连续 AOE + 濒死求桃 + 20 张手牌叠加 | 动效层 `enabled:false`；Ask 全程可点；队列上限 32；无残留牌位、无闪烁、无卡死 | 自动+人工 |
| V8-43 | **他人座位阶段文字与倒计时条紧挨** | 3/4/5/8 人局 × 四档视口（1024×640 / 1280×800 / 1600×900 / 1920×1080）逐座位量测 | 文字底边 == 条顶边（间距 0）；条与武将图下沿之间恒有 `breathGap=clamp(0.025·H,3,6)`dp 且该区无任何控件；`SeatUnit` 总尺寸不变、8.1.4 坐标表零改动；`s` 缩放后仍紧挨 | 自动+人工 |
| V8-44 | **`SeatTurnStrip` 达标态 / 降级态四态** | ① `askState` 到位（D-01 已补）；② 仅 C-04 到位；③ 均未补；④ AI / 托管 / `reduceMotion` | ① 他人条精确收缩 + 显「N s」，与服务端 `timeout_ms` 同步、两客户端差 ≤1s；② 参考计时、不显秒数；③ 恒静态满条且**不使用 `play_time_sec` 冒充**；④ 暗态 / 零入场动画；8 座位不并发跑动画（≤3 组）；任何态紧挨关系与 `breathGap` 不变 | 自动+人工 |
| V8-45 | **官方标准：他人出牌时间全场可见（D-01 收口）** | 8 人局、两个真人客户端同时观战同一他人的出牌阶段；再测超时 / 正常应答 / 回合切换 / 断线重连 | 两客户端 `decider_seat` 一致、`SeatTimerBar` 同步收缩且剩余秒数差 ≤1s；超时与应答同步清条；重连窗口显暗态不编造秒数；阶段文字「出牌阶段」光效与条零间距紧挨；`AskStatePush` 到达房间每个真人座位 | 自动+人工 |
| V8-46 | **广播隐私（暗牌不泄露）** | 抓包检查 `AskStatePush` 全字段；对局中他人出【过河拆桥】/ 选将期 / 本人手牌 20 张 | 广播体**零** `options` / `hero_candidates` / `card id` / `prompt` 明文 / 手牌 / 判定区内容；旁观座位只能看到「谁在应答 · 类型 · 剩余时间」，看不到任何具体牌或候选武将；`AskPush` 仍只发 `decider_seat` | 自动+人工 |
| V8-47 | **武将 hover 详情（官方标准）** | 8 人局逐一 hover 他人武将图；再测本人框与回放页；构造 `sgs_core/data` 缺失与未知 `heroId` | 浮层显武将缩略 / 势力 / 武将名 / `hp·maxHp` 勾玉 / 全部技能中文 `desc` 全文 + 类型徽章 / 「N 号位 · 昵称」；不显他人具体牌与未亮明身份；数据缺失时只显武将名 + 势力 + 昵称且显「技能资料暂不可用」，无空白框、无编造；hover `200ms` 出、移开即收 | 自动+人工 |
| V8-48 | **hover 浮层边界与性能** | 四档视口量测 8 个座位的浮层位置；`reduceMotion`；同时快速扫过多个座位 | 靠边界水平 / 垂直翻转，浮层**零**进入 `stage` 禁入矩形、不与 `SeatTurnStrip` 重叠；并发恒 ≤1 个浮层；只用 `opacity/scale` 过渡，零 `Glow` / `Blur` / 位图；8 人局 ≥55fps（V10-22 同源）；长按 `400ms` 的触摸等价路径存在 | 自动+人工 |

#### 8.12.1 2026-11-15 全面复审修订说明（代码与方案书同步）

> 本表逐条登记「方案书 ↔ 代码」差异的处置结论。**判据来源**：`S10_ch8_测试与验收.md` 的 L1（97 项）/ L2（48 项）门禁、§4.0 本地假态演示场景取证、`ch8_shots/` 截图复截、Release + Mock 双构建零 error/零 warning 记录。改动**只留工作区，未提交版本库**；本章**零**服务端插件改动。
>
> **本章复审的两个特点**（与前几章不同，先交代清楚）：
> ① **缺陷在「空数据位」下全不可见**。正式产物跑起来是「手牌 5 张、无装备、无判定、无状态标记、无 Ask」的空壳，D8-8…D8-14、D8-16 这 8 条互相压叠的缺陷**一张都看不出来**。本轮靠 §4.0 的 Mock 变体把每个数据位填满（`SGS_MOCK_DEMO` / `SGS_MOCK_HAND` 环境变量驱动，**不新增公共 API**，`build-mock` / `install-mock` 与正式安装隔离）才暴露出来。
> ② **方案书自身有 3 处几何自相矛盾**（D8-5 / D8-9 / D8-17），且都表现为「两表各写各的、相加越界」。这类必须回到 8.1.3 红线与 8.1.4 基准表做裁决，不能按任一张表直接照抄。

| # | 差异 | 处置 | 理由 |
|---|---|---|---|
| D8-1 | `SeatUnit.qml` 的 `heroArt`（自身 `y=0.15H`）与底部信息带（`y=0.845H`）内子项仍按**整卡**比例定位，整卡叠层系统性下移 0.15H / 0.23H | **改代码** | 手牌胶囊飘到 `stage` 下缘、装备栏压住阶段文字、距离胶囊被裁，三项都是用户可见。子项一律改「绝对比例 − 父项偏移」，并取消图区 `clip`（否则 `0.15H` 以上被切）。补 `V8-43a` |
| D8-2 | 位次汉字用 `font.body`，`0.24W≈30dp` 放不下三个汉字，实测显「二…」 | **改代码** | 8.2.1 要求显完整「N 号位」。改 `caption` + `Text.Fit` + `minimumPixelSize: 8`；座身尺寸不动 |
| D8-3 | 他人手牌胶囊写「手牌 N 张」，`0.34W` 必然 elide，实测显「手…」 | **改代码** | 8.11.4 / V8-38 本就要求只显张数（不泄露具体牌），原文案既违规又放不下 |
| D8-4 | `StageScene.qml` 三段满高暗框 + 牌堆位绝对定位叠加，「牌堆 —」压住牌面、与出牌者位/目标位互相遮挡 | **改代码** | 8.1.1 要求表演区内四席互不遮挡。改左右两段「上牌堆 + 标签 + 段底座位名」纵向排布 |
| D8-5 | 8.2.2 表内自相矛盾：`HeroNameTag` 定宽 `0.78·w`（右缘 `0.68·w`）与右上角行起点 `0.62·w` **重叠 0.06·w**，同表又写「不重叠」 | **改代码 + 改方案书** | 实测「未」被压掉一半、身份徽越框 6dp。`HeroNameTag` 改内容自适应 `clamp(内容宽, 0.42w, min(0.78w, 0.72w))` 且右界 ≤ `0.62·w`；右上角行改 anchors 双向夹紧。8.2.2 表同步并登记 D8-5 |
| D8-6 | QML 陷阱两处：`signal guessChanged` 与属性自动信号重名（`Duplicate signal name` → 整类型不可用）；`QtObject` 内嵌 `Timer`（`Cannot assign to non-existent default property`） | **改代码** | 两者都让 `SeatRing` / `StageScene` 整类型加载失败，`GamePage` 直接白屏。改名 `guessPicked`；`StageModel` 显式声明 `property Timer`。**`ninja rc=0` 抓不到这类错**，只有 L2「零 QML 告警」能抓 |
| D8-7 | `panels/AskOverlay.qml` 重复承载「倒计时条 + 确定/取消按钮 + 提示文字 + 选项」，与 8.1.1 / 8.7「Ask 浮层**只**渲染选项」冲突；且自带全屏 `MouseArea` 遮罩吃掉座位 hover 与指示线 | **改代码** | 职责重叠造成倒计时两处显示、读数还不一致（见 D8-18）。整文件重写为只渲染选项网格：`visible: active && hasOptions`、零 `CountdownBar`、零「确定/取消」、遮罩无 `MouseArea`；固定 `panelW = clamp(0.62W,420,680)` / `panelH = clamp(0.34H,160,220)`、中心 `(0.5W, 0.72H)`。提示 / 倒计时 / 按钮分别归 `PromptStrip` / `CountdownBar` / toolRow。补 `V8-1e/1f` |
| D8-8 | 8.2.1 把状态标记与身份徽**都**锚在 `(0.80W, 0.17H)`，必然互相遮盖；竖排 5 枚还压住右侧技能 chips | **改代码 + 改方案书** | 两控件同锚属表格笔误，实测糊成一团、身份徽不可辨。标记改横排 `(0.24W, 0.43H, 0.52W, 0.12H)`、`markSize = max(9, 0.10W)`、`spacing = dp(2)`、`maxMarks: 5`（`Repeater.model` 末尾 `slice`）；8.2.1 表同步。补 `V8-25c` |
| D8-9 | 8.2.1 势力徽 `0.20W @ 0.02H` 纵向到 `0.32H`，而 `EquipMini` 从 `0.27H` 起 —— **方案书自身重叠 0.05H** | **改代码 + 改方案书** | 实测「武」被压掉上半。势力徽缩到 `0.14W`、上移到图区内 `y = 0.005H`；8.2.1 表同步 |
| D8-10 | `EquipMini` 行尾挂「范围 N」，`0.22W≈32dp` 装不下，整行 elide 成「武…」，连牌名都看不见 | **改代码 + 改方案书** | 范围已由 `DistanceTag` 独立承担，重复展示既挤爆又违反「一个信息一处展示」。去后缀 + `fontSizeMode: Text.Fit` + `minimumPixelSize: 6`；8.2.1 表同步。补 `V8-4a` |
| D8-11 | 距离胶囊 `0.36W @ 0.44–0.54H` 与状态标记横排区（`0.43H` 起）交叠 | **改代码 + 改方案书** | 8.2.1 两行各自成立但相加越界。收到 `(0.36W, 0.44H, 0.28W, 0.10H)` 并抬 `z`；8.2.1 表同步 |
| D8-12 | `SeatTurnStrip` 三段 `0.025+0.065+0.045 = 0.135 > 0.125`（`0.845−0.72`）→ 条必然越出座位卡 `0.01H`；且「阶段文字 + 号位 + 秒数」挤一行 | **改代码 + 改方案书** | 8.1.3 红线① / V8-43 要求「文字底 == 条顶、间距 0、不越框」。三段改精确闭合 `0.025(呼吸) + 0.065(文字) + 0.035(条) = 0.125`；秒数移入 `sgs.seatStripMeta`（`x:0.70W`、`width:0.28W`，仅达标态显 `N s`），号位不再重复（顶部横幅已有）；`SeatTimerBar.implicitHeight = barHeight`、删底部秒数 `Text`。8.2.4 表同步 + D8-12 说明。补 `V8-43c/43d` |
| D8-13 | `AoeFx` 结算条挂在 `stage` 内，与目标位 / 弃牌位抢同一区域 | **改代码 + 改方案书** | 8.1.1 要求表演区内四席互不遮挡。移出 `stage`，改挂 `stage.y + stage.h + dp(8)`，宽 `min(dp(700), ringArea.width − 2·(seatW+34))`；8.1.1 同步 + D8-13 说明 |
| D8-14 | 技能 chips 用「·锁定 / ·主公」**后缀**拼在名字后，`56dp` 胶囊里名字被截成 2 字，「已」角标无处安放 | **改代码 + 改方案书** | 8.10.2 要求「技能名完整可读 + 类型可辨」。类型视觉改由**左侧字形**承担（锁定=实心方块 + `bgControl` 加深 + `goldBright` 描边 / 主公=45° 金菱形 / 触发=空心圆 `goldDim` / 主动=实心三角），去掉后缀；8.10.2 / 8.10.3 同步。补 `V8-11c` |
| D8-15 | `modules/game/src/game_client.cpp` 的 `refreshPlayersFromState()` 中 `equipSlots` 只填 `nameCn`，缺 `suit/rank/suitName/rankName/cardType` | **改代码** | `EquipSlotView` 拿不到花色点数与牌型 → 花色角标恒空、`cardType` 判空。属第 2 章契约字段落地缺口（不是协议缺陷，不影响服务端）。补 5 字段，`V8-4.1` 逐键断言 |
| D8-16 | 8.2.2 表把「手牌 当前/上限」「范围 N」「需弃 M 张」写成**同一行三栏**，190dp 实测 elide 成「需弃 …」 | **改代码 + 改方案书** | 8.11.4 要求「需弃 M 张」完整可读（本就是要玩家立刻看到的数字）。拆行 —— 行 2「手牌 当前/上限　范围 N」、行 3「需弃 M 张」（`visible: needDiscard > 0`、`textDanger`、不省略）；8.2.2 表「行 2 统计 / 行 3 预留」两行同步。补 `V8-16c` |
| D8-17 | **方案书自相矛盾**：8.1.1 信息条 `(padX,padY,…,28)` 占 12–40、计时条 `padY+28+8` 占 48–54，而 8.1.2 / 8.1.4 顶排 `topY = padY + 0.025·centerH = 25` 占 25–194 —— 三条带正面相交 | **改代码 + 改方案书** | 实测 1280×800 八人局顶排座位卡整齐**切断信息条金色下边框**（重叠 19dp）；`--dump-geometry` 实测 `centerArea=0,44,1024,516`、顶排 `seat.2..4.y=68.9`（全局 112.9）vs 信息条全局 44–88。**不选「顶排下移」**：8.1.3 红线③ 与 V8-43 要求 8.1.4 坐标表零改动，下移会把 `seatW` 从 127 压到 106（实测）。改为顶部两条**横向让位**：`topRowLeft(cw,nTop,seatW) = (cw − (nTop·seatW + (nTop−1)·gapTop)) / 2`、`infoBarW = clamp(round(min(cw − 2·padX, topRowLeft − padX − gap)), 160, cw − 2·padX)`（3/5/7 人 321、4 人 421、6/8 人 222）；信息条只留 8.1.1 三项，「你的回合 / 等待 N 号位操作」下沉 `PlayTimerBar`；计时条行高 18dp（6dp 条身 + 12dp 字位），行底 60 < 8 人局侧列 `y=61.25`。8.1.1 表 + D8-17 说明同步；`main.cpp --dump-geometry` 增 `sgs.gameInfoBar` / `sgs.playTimerBar`。补 `V8-36b/36c`（L1）+ `V8-R11`（L2，3/4/8 人实测零交叠） |
| D8-18 | **违反 8.7 红线**：用 `Date.now()` 墙钟算剩余（NTP 校时 / 改系统时间会跳变甚至倒退），且**两套 200ms `Timer`** 各算一套（一套 `askRemainMs`、一套递减 `askRemaining`）→ `PromptStrip` 的 `CountdownBar` 与 `PlayTimerBar` 互相漂移；另 `hasAsk` 只看 `ask.type !== undefined`，不判 `currentAsk.seat == mySeat`；超时后条仍留空槽 | **改代码 + 改方案书** | 2.5 第 6 条是硬红线（单调钟、所有条共享同一读数、不得各自起 Timer、禁墙钟）。新增 C++ 单例 `Sgs.Core/SgsMonotonicClock`（`QElapsedTimer`，`apps/sgs_qt/clock/`，`qmlRegisterSingletonInstance` + `CppOwnership`），`askStartMs` / `turnStartMs` 改存**单调读数快照**；**合并为全页唯一 200ms `Timer`**（推 `askTick` + 置超时态）；`hasAsk` 增加 `askIsMine`（缺 `seat` 字段按本人兼容旧基线）；`CountdownBar` 超时清条。8.2.4 E 表 + D8-18 说明同步。补 `V8-8.3/8.4/8.5` |
| D8-19 | **超时后 Ask 面板没有真正失效**：`askTimedOut` 只接到 `PromptStrip` 的「确定/取消」与 `confirmEnabled()`，**选项网格 `ask: (hasAsk && …)` 仍可点** | **改代码** | 玩家超时后再点选项只会被服务端以 `10021`（`ask_seq` 不匹配）拒掉，表现为「点了没反应」；`G-03` 明确要求超时面板禁用。接线补 `&& !root.askTimedOut`，超时后 options 与倒计时条同时收起（语义一致）。`V8-8.5` 由「超时清条」扩为「倒计时条 / 选项网格 / 确定取消**三处同时失效**」 |
| D8-20 | **尺寸与夹紧基准用错**：8.2.5 规定 `w = clamp(0.30·centerW, 220, 340)`、`h ≤ 0.46·centerH`，实现注入的是整窗 `root.width/root.height` | **改代码** | 1280×800 实测浮层宽出 **22dp**、1024×640 宽出 **66dp**；夹紧上界也按整窗算，浮层会被夹到右侧**聊天区**上（`centerW=1024 < root.width=1280`），违反 4.5.5 红线 2。改为注入中央区矩形（`centerArea.mapToItem(null,0,0)` + `width/height`），`HeroDetailCard` 以 `bounds.w/h` 派生 `sceneW/sceneH`，水平换侧与两轴夹紧全部落在中央区内。补 `V8-48e` |
| D8-22 | ★#192（2026-11-16 用户定稿）：PVE 点将/禁将布局不合理——原把全部武将平铺在设置弹窗里上下滚动 + 搜索，点将/禁将各一套列表，1024×640 下只露几行 | **改代码 + 改方案书** | ① 新增 `dialogs/HeroPicker.qml`：按包分组（分组键 = `heroCatalog()` 的 `pack`）、左列 `SgsTabRail` 包名竖排 tab、右列可搜索武将列表（搜索跨包）、点将单选 / 禁将多选 + **包级「全选本包 / 反选」**、hover 显技能 desc；② `PveSetupDialog` 的点将/禁将改为「摘要 + 按钮」（`openPicker("pick"|"ban")`），删掉内嵌 `pickView`/`banView`，结果经 `accepted → applyPickerResult()` 回写；③ 叠加方式**不进 `DialogLayer`**（该层同时只挂一个 `dialogId`，两层需共存且取消不丢编辑副本），由 `PveSetupDialog` 常驻实例 + `visible: pickerOpen` 叠加；④ 顺带修两处真缺陷：底部状态行与两按钮同行在 1024×640 超出框宽被 `clipContent` 两端裁掉（改两行布局）、诊断预置用 `selected.push()` 原地改 var 数组不 emit 变更导致「已禁 0 / 8」不刷新（改整体赋值）；⑤ `MockGameClient::loadGameData` 原为空实现 → `heroCatalog()`/`heroSkills()` 恒空，点将/禁将弹窗与技能 hover 在假态下全不可见（截图为空列表 = 假绿），改走与真实客户端同一个 G-07 入口 `sgs_load_game_data`；⑥ 新增诊断开关 `--picker-mode <pick\|ban>`（禁将态必须先点按钮才可见，取证需能直接钉进去）；⑦ 判据新增 `V7-6av~bd` 九条（弹窗存在/qrc、入口按钮化且不再内嵌列表、按包分组、包级全选反选函数体与接线、弹窗内上限与候选池校验、回写链路、hover 技能、越权控件、零写死样式）。7.1.2 / 7.1.2.1 同步 |

**（2）判据修订（必须写理由，防假绿）**

| 判据 | 原判据 | 现判据 | 理由 |
|---|---|---|---|
| `V8-43a` | 文字高 `0.07H`、文字底 `0.095H` | 文字高 **`0.065H`**、文字底 **`0.09H`** | 三段必须闭合到条区总高 `0.125`（`0.845−0.72`）：`0.025+0.065 = 0.09`、`0.09+0.035 = 0.125`。原 `0.07/0.095` 加 `0.045` 条高得 `0.21`，判据本身与几何不自洽（同批新增 `V8-43c` 闭合式、`V8-43d` 秒数归属） |
| `V8-1e` | 读原文判「零『确定/取消』」 | 改读 `code()`（去注释源码） | 注释里写「不再承载确定/取消」被误判违规。判据目的是禁**实现**里有按钮，注释不应命中 |
| `V8-R1` | 断言 `n == N-1` | 改判 `n == N` **且** 槽位数 == `N-1` | `seatlayout.n` 是**总人数**，槽位数才是 `N-1`（本人坐用户区、不在环内），原断言把两个口径混用 |
| `V8-4c` | 只判「判定区 `Math.min(len,3)`」 | 增判「横坐标收在 `0.24–0.76W`」 | 3 枚判定原右缘压住主公「主」角标（`0.89W`），只判数量发现不了 |
| `V8-16` | 断言 `MyHeroFrame` 含「需弃」/`handLimit`/`textDanger` | 改断言 `GamePage` 手牌计数块（`"手牌 "+myHandCount`/`"/"+myHandLimit`/`"需弃 "+min_choose`/`"范围 "+myAttackRange`/超限转 `textDanger`）+ 反向断言 `MyHeroFrame` 代码体不含「需弃」（#193 迁出） | 手牌计数从 MyHeroFrame 迁到手牌区右上角（D8-21），判据换落点不放宽 |
| `V8-8.1` | 断言「托管行 → 阶段快捷行（阶段色 + 设置）→ 提示行」 | 改断言 toolRow 三段（托管 `dp(64)` 小按钮 + `phaseBox` `visible:root.showPrompt` 条件 + 状态小字），含「无设置快捷钮」语义 | #193 toolRow 新形态（D8-21），「设置」快捷钮已删（红线③） |
| `check_s10_ch3.py` `V3-17a` | `Image` 检查范围 `controls + components + fx` | 收回到 `controls/`（方案书 V3-17 原文范围），另加 `V3-17c` 白名单来源 | 8.2.1 / 8.2.3 明确要求座位卡用 `image://sgs/hero/` + `PreserveAspectCrop`，原判据把范围擅自扩大，与本章要求直接冲突 |
| `V3-17c` | 读去注释后的 `QML_CODE` | 读原文 `QML_TEXT` | `//` 落在字符串 `"image://sgs/hero/"` 内被去注释逻辑截断成 `"image:`，产生 3 个误判 |
| `V3-21k` | 正则 `ratio: totalMs > 0 … : 1.0` | 随代码改写为 `totalMs > 0 ? (dimmed ? 1.0 : …) : 1.0` | 暗态要求「恒静态满条」，原写法把 `dimmed` 放外层，语义不变但可读性差且与判据不一致 |
| `V4-3a` | 关键词含「Mock」即 FAIL | 保留判据，改 `SeatRing.qml` 注释措辞为「替换实现」 | 判据目的是禁**实现**依赖 Mock 数据；注释描述性用词不应命中 |
| `M8-5` 结论数字（非判据） | 原写「14 张全见 / 15 张起滚动」 | 改「`nMax ≈ 37`，20 张仍全可见」 | 原数字按更小的可用宽推算。实测 1600×900：`avail≈871dp`、`cardW≈78dp`、`minStep≈22dp` ⇒ `nMax = 1+floor((871−78)/22) ≈ 37`。**8.5.1 公式未变**，只纠结论数字；判据 `V8-26a/26b` 仍断言公式本身，不写死 `nMax` |
| `V8-6` | `"legalTargets" in g` | 断言赋值源即 `queryLegalTargets()` 结果 + 反向禁止 `legalTargets.push` | 子串蕴含：源与果同名，只要文件里出现过就算通过。8.9 最硬的红线不该靠字样守住 |
| `V8-22` | `not bad_img` | 补「扫描根 + `heroes/` + `cards/` 目录必须存在、`os.walk` ≥2 个目录」；**不**要求必须有图 | 空集合假绿；但 2.6.5 允许美术资源整体缺席，不能反向要求必须有图 |
| `V8-24b` | `"rotation: 0" in ring and "8.1.2" in read(RING)` | 去注释代码里 `rotation:` 恰一次且为 `0`，反向禁 `rotation: -` / `rotation: Math` | 查注释假绿：第二条只是「注释里出现过 8.1.2」，对「按座次旋转」零约束 |
| `V8-26c` | `"topReserve" in hand and "topReserve" in hand` | 容器 12dp 常驻 + 牌位 `y: root.topReserve + …` + `CardFrame` 选中 `y: -12dp` | 同一个词查两遍；上浮是两端配对关系，只查一端会漏「留了空位但牌没上浮」 |
| `V8-32` | `"count" in ring`（恒真） | 形参恰为 7 个、逐 dp 搜索、无 `N === 3..8` 硬分支、调用只传视口+人数 | 8.1.2 / V8-32 的核心是「官方牌尺寸不随人数变」，原判据无判别力 |
| `V8-4.1` | 只查 3 键且全文件搜 | 从 `equip` 槽块切片断言 **5 键**齐全 + 取值来源 | D8-15 要补的正是 5 字段；全文件搜会把 `put_card_info` 同名字段误当已补齐 |
| `V8-17d` | `"求桃顺序" not in g.replace(...)`（replace 是死代码） | 三端接线正向断言 + 反向禁 `taoQueue/taoOrder/taoList/askOrder` | 恒真尾巴：实际只做了「文件里没有那四个字」 |
| `V8-43c` | `abs((0.025+0.065+0.035)-(0.845-0.72)) < 1e-9` | 正则从 `SeatUnit.qml` **读出** 7 个量再算三段闭合，读不到即 FAIL | **常量自证**：两边都是判据自己的数字，QML 改成什么数都恒成立，「文字底 == 条顶」其实从未被校验 |
| `V8-48b` | `"翻转" in read(HDC)` | 断言换侧逻辑 + `rectsOverlap(x, clampedY, stage)` + 水平/垂直两端夹紧 | 查注释假绿：8.2.5 要的是几何翻转，原判据对位置零约束 |
| L2 `R7a/7b`、`R8a…R8d` | 只跑 1280×800 一档；`R8a` 全 0 也算相等 | 四档全量、按档累积失败；`R8a` 要求每档真 7 组且四档都跑过 | 8.1.3 / V8-43 明写「× 四档视口」，只跑 1 档等于验 1/4；且 `0==0==0==0` 是空集合假绿 |
| L2 `--no-live` 退出码 | 21 项 SKIP 不进退出码 → `rc=0` | 新增 `Checker.skip()` 逐项登记；`return 0 if (failed==0 and skipped==0) else 1` | 与第 3 章 L2 同口径（SKIP ≠ 通过）。原行为会让无桌面机器上的 `--no-live` 被误当「整章全绿」 |

> 兼容性：收紧本身不改条目数；另按 D8-20 新增 `V8-48e` 一条，L1 终态 **98**、L2 仍 **48**（`--no-live` 下 27 通过 / 21 跳过 / rc=1）。汇总行保持 `TOTAL passed=N failed=M` 前缀，`run_gates.py` 正则无需改动。

**（3）「方案书已写、代码里根本没有」的补实现（只改代码 + 补判据）**

| 条款 | 原来缺什么 | 本轮落地 | 新增判据 |
|---|---|---|---|
| 8.1.1 Ask 浮层职责 | 浮层承担提示 / 倒计时 / 按钮（D8-7） | 重写为只渲染选项 | `V8-1e` `V8-1f` |
| 8.1.1 顶部条让位 | 信息条 / 计时条取全宽，与顶排相交（D8-17） | `layout.js::topRowLeft/infoBarW` 横向让位；`--dump-geometry` 增两条几何 | `V8-36b/36c` `V8-R11` |
| 8.6.1 本人回合横幅 | 无任何回合开始提示 | `turnBanner`：`objectName: "sgs.turnBanner"`、`Behavior on fade`、`bannerTimer 1400ms`、由 `code===1 && st.seat===mySeat` 触发 | `V8-6.1` |
| 8.7 单调钟 | QML 无单调时间源，实现改用 `Date.now()` + 两套 Timer（D8-18） | `Sgs.Core/SgsMonotonicClock` + 唯一 200ms Timer + `askIsMine` + 超时清条 | `V8-8.3/8.4/8.5` |
| 8.8.1 toolRow 三段（★#193） | 只有一排按钮堆叠 | 托管小按钮(`dp(64)`) → **阶段提示 `phaseBox`**（阶段色，`visible: root.showPrompt` 条件显示）→ **状态小字**（`elide`、「等待 X 号位操作」/ 房号）；**无设置快捷钮**（红线③）；**确定 / 取消 / 结束出牌不入此行**（结束出牌只在 `PromptStrip`） | `V8-8.1` `V8-8.2` |
| 8.10.2 `kind` 七值透传 | 技能只有 `id/name`，`kind` 丢失 | `normalizeSkills()` 透传 `kind`，派生 `sid/skind/isLordSkill/granted/usedOnce`；获技能补 `granted: true` | `V8-11b` |
| 8.10.3 技能类型视觉 | 无类型区分（原用后缀，见 D8-14） | 四类左侧字形 + 锁定态「`bgControl` 加深 + `goldBright` 描边」 | `V8-11c` |
| 8.10.4 获技能 / 已发动 | 无虚线框、无「已」角标、无本地已用态 | `ShapePath.DashLine` 虚线框（须 `import QtQuick.Shapes 1.15`）+「获·」前缀；限定 / 觉醒已用 → 置灰 `0.55` + 「已」角标；注入链 `GamePage.usedSkills`（`markSkillUsed()` 由 `code===12` 驱动，只认 `kind ∈ {limited, awaken}`）→ `SeatRing.seatUsedSkills` → `SeatUnit.usedSkills` | `V8-11d/11e/11f` |
| 8.11.4 弃牌统计行 | 只在本人框显「需弃」，面板顶部无统计 | `discardStat` 常驻「手牌上限 N · 需弃 M 张（已选 k/M）」；`N = handLimitOf(mySeat)`、`M = currentAsk.min_choose`（**不信本地算**）；`promptLine()` 去重（阶段名与 prompt 相同时只显一次） | `V8-16b` |
| 8.11.5 濒死三件套 | 只有座位 `dying` 染色，「求桃」文案、全屏提示、求桃金线都没有 | `sgs.dyingVignette`（4 条 `Rectangle.gradient` 边缘渐晕，**零 Blur / ShaderEffect**、`enabled:false` 不吃鼠标、`opacity:0.30`）+ 中央 `sgs.dyingText`「X 号位濒死，求桃」+ `refreshTargetLines()` 末尾按 `pubDeciderSeat → dyingSeat` 加 `variant:"tao"` 金线；**不显示求桃顺序队列** | `V8-17b/17c/17d` |
| 8.4 判定区收窄 | 3 枚判定右缘压主公「主」角标 | `(0.24W, 0.15H, 0.52W, 0.10H)`、单枚 `0.16W × 0.10H`、`clip: true` | `V8-4c` |
| 8.6 指示线求桃变体 | 只有 `single/multi` 两变体 | 增加 `variant: "tao"` | `V8-35b` |

**（4）本章交付增量**

- 新增 C++：`apps/sgs_qt/clock/SgsMonotonicClock.{h,cpp}`（`Sgs.Core` 单例，`QElapsedTimer`，全章唯一时间源）。
- 改造：`js/layout.js`（`gapTopOf` / `topRowLeft` / `infoBarW` / `stageRect` / `seatRects` 去掉 `topPad` 形参）、`pages/GamePage.qml`、`components/{SeatUnit,MyHeroFrame,SeatTimerBar,PlayTimerBar,HpBar,StatusMarks}.qml`、`fx/{StageScene,StageModel,AoeFx}.qml`、`panels/AskOverlay.qml`、`main.cpp`（`--dump-geometry` 增 2 个 `objectName`）。
- 契约侧：`modules/game/src/game_client.cpp`（`equipSlots` 补 5 字段）。
- 门禁：L1 `check_s10_ch8.py` **98 项**（+6：`V8-36b/36c`、`V8-8.3/8.4/8.5`、`V8-48e`）、L2 `check_s10_ch8_runtime.py` **48 项**（+3，`V8-R11`）。
- **服务端零改动**：本章改动全部在客户端与客户端契约解码侧；`sanguosha_cpp_plugin` 与 `install-release/windows-x64-mingw/` 下的 `galaxy_server.exe` 及其插件 / 配置**无需重新部署**。

---

## 9. Ask 交互体系（F-35…F-40）

**本章是"UI 与逻辑解耦"最关键的落点**：所有 Ask 面板只做"把服务端下发的 `options` 渲染出来、把玩家的选择按语义回传"，**不做任何合法性判断**。

### 9.1 `currentAsk` 数据结构（客户端解码后，UI 唯一输入）

| 键 | 含义 | 来源 |
|---|---|---|
| `seq` | Ask 序号（回传必须原样带） | `AskPush.ask_seq` |
| `type` | `AskType` 数值 | `AskPush.ask_type` |
| `seat` | 应答者座位 | `AskPush.decider_seat` |
| `actor` | 发起者座位（-1 = 系统） | G-02 |
| `prompt` | 提示语 **key**（★服务端下发的是英文内部 key，如 `play_phase`/`guohe`，**UI 禁止直接展示**，必须经 2.5 的 `i18n.js` 映射成中文） | `AskPush.prompt` |
| `options` | 选项数组 | `AskPush.options` |
| `min_choose` / `max_choose` | 选牌/选项数量约束 | field 7/8 |
| `target_min` / `target_max` | 目标数量约束 | field 10/11 |
| `depth` | 嵌套深度（>0 表示嵌套询问） | field 12 |
| `timeout_ms` | 超时时长 | G-01 |
| `hero_candidates` | 选将候选 `hero_id` 列表（字典序，下标稳定） | field 13 |

`options[]` 元素（可能为以下之一或组合）：`card{cardId,rawId,suit,rank,type,name,nameCn,code}` / `target_seat` / `option_id` / `viewas_skill` / `group_id`。

★**`card` 的补齐口径（S10 第 9 章审查定稿，`GameClient::decode_card_info`）**：协议 `CardInfo` 只下发
`(id,suit,rank,type,name)`，上表 8 个键由客户端补：`cardId`/`rawId` = `id`；`code` 按 `id` 查 `sgs::card_spec`
（`code` 永远是**实体牌**的英文码）；`nameCn` 按 **(type,name)** 反查（**不能按 id** —— 转化技选项的
type/name 是转化后牌面、id 仍是实体牌，按 id 会显示成实体牌名）。`suitName`/`rankName`/`typeName` 由
`sgs::to_string` 给出，★**它们是内部枚举名**（`SPADE`/`HEART`/`BASIC`…），**不得直接上屏**：花色一律经
`ask_answer.js::suitCn()`（数值 0–3 → 黑桃/红桃/梅花/方块，英文名只作旧数据兜底）映射；点数用
`rankName`（`A`/`2`…`K`，本身就是上屏字形）。把内部枚举名直拼上屏属缺陷（判据 `V9-12a/12b`）。

★**proto3 零值语义（易错点）**：`CardInfo` 的四个 uint32 字段在**值为 0 时不上线**（服务端写入侧是
`if (c.suit) …`）。因此解码必须把「字段缺失」解释成 **值 0**（suit 0=黑桃 / type 0=基本牌 / name 0=【杀】），
不能用 `contains()` 当门控 —— 否则所有基本牌与【杀】都拿不到 `nameCn`，GUI 逐张显示「第 N 张」，
而 Mock 自带 `nameCn` 会让截图完全正常（假绿）。

### 9.2 面板工厂与 `AskType` 映射（F-35）

`AskPanelFactory` 按 `type` 分派，**未登记的类型一律落到 `GenericAskPanel`**（F-39）：

★**实现约束（S10 定稿）**：映射表与应答 payload 构造**集中在唯一一个纯逻辑文件**
`qml/ask/ask_answer.js`（`PANELS` 常量对象 + `buildAnswer()`）；`AskPanelFactory.qml` 只做
`Loader.source = panelInfo.file`，**QML 内零 `type` 数值 `if/switch`**（14.6 第 1 条「QML 无规则判断」）。
新增类型只允许改 `ask_answer.js` 的一行 + 加一个面板文件，不得在 QML 里写分支。

| type | 名称 | 面板 | ★服务端产生点（S10 实测，`sgs_core/src` 赋值点计数） | 交互要点 |
|---|---|---|---|---|
| 0 | `YES_NO` | `YesNoPanel` | **3 处**（`engine.cpp:931/1861/3304`） | 是/否两按钮；回传 `chosen_indices=[0]`（是）或 `[]`（否）。★**这是当前主动技的实际载体**（"是否发动【仁德】"），故技能名需从 `prompt` key 映射出中文；★**主动技的 UI 由技能浮条 + 胶囊高亮承载（8.10.2），不自动弹模态框**，只有非主动技 `YES_NO` 才走 `YesNoPanel` |
| 1 | `CHOOSE_CARD` | `AskCardPanel` | **7 处**（含 `simayi.cpp:51` 的【鬼才】改判） | 选牌（1..max），回传 `chosen_cards` |
| 2 | `CHOOSE_TARGET` | `AskTargetPanel` | **7 处** | 选座位，回传 `chosen_targets`；★点选入口在**座位环**（`GamePage.onSeatClicked`），不在面板内 |
| 3 | `CHOOSE_CARD_AND_TARGET` | `AskCardTargetPanel` | **2 处**（`guojia.cpp:58`【遗计】、`liubei.cpp:68`【仁德】） | 先牌后目标，两段式；★牌数与目标数**分开**校验（牌数比 `min/max_choose`、目标比 `target_min/target_max`），不得把目标数并进牌数上限 |
| 4 | `CHOOSE_OPTIONS` | `AskOptionsPanel` | **5 处**（`huaxiong`【耀武】/`xiahoudun`【刚烈】/`zhouyu`【反间】/`zhugeliang`【观星】/`weapon.cpp:327` 寒冰剑类） | 多选项（`option_id/option_label` 已下发，G-09）；`option_label` 为英文 key，须经 `i18n.js` 翻译；回传 `chosen_indices=[option_id]` |
| 5 | `DISCARD` | `DiscardPanel` | **1 处**（`engine.cpp:1416` 弃牌阶段） | 多选手牌到 `min_choose` 张，回传 `chosen_cards` |
| 6 | `RESPOND_SHAN` | `RespondPanel`（闪） | **1 处**（`engine.cpp:4136` 三元 `response_basic==SHAN ? RESPOND_SHAN : RESPOND_SHA_FOR_DUEL` —— 本行只计三元前半） | 可选闪 + "不响应"；转化技（【倾国】【龙胆】）项的 `viewas_skill` 必须原样回传 |
| 7 | `RESPOND_SHAN_DUAL` | `RespondPanel`（双闪） | **0 处**（全仓无 `ask_type = RESPOND_SHAN_DUAL` 赋值，只有 trustee/ai 消费分支。★「双闪」实际由 `settle_.need=2`（`engine.cpp:3918-3927`，【无双】①）+ 同一 `RESPOND_SHAN` 重复询问实现，见 `engine.cpp:4045-4118` → 真实链路不可达） | 需选 2 张，不足 2 张时"不响应" |
| 8 | `RESPOND_SHA_FOR_DUEL` | `RespondPanel`（决斗） | **2 处**（`engine.cpp:2405` 决斗 + `engine.cpp:4137` 对【杀】的响应，即上条三元后半） | 出杀或受伤 |
| 9 | `RESPOND_TAO_SELF` | `RespondPanel`（自救） | **1 处**（`engine.cpp:974` 三元：`s == dying_.seat`） | 桃 / 酒（S10）/ 不救 |
| 10 | `RESPOND_TAO_OTHER` | `RespondPanel`（救他人） | **1 处**（`engine.cpp:974` 三元另一半） | 同上，且**必须提示被救者座位**（`actor`）：副行由 `respondHeadline()` 拼「（N 号位）」，标题由 `respondCaption()` 覆盖 —— 服务端 9/10 共用 prompt key `dying_peach`，i18n 单条文案说的是「救回自己」，不覆盖则救队友时标题与语义反向 |
| 11 | `RESPOND_WUXIE` | `RespondPanel`（无懈） | **1 处**（`engine.cpp:3977`） | 无懈可击或放弃 |
| 12 | `RESPOND_GIVE` | `AskCardTargetPanel`（给牌，两段式：① 选牌 ② 选目标，同浮层） | **0 处**（【遗计】【仁德】走 `api_give_hand` 内部处理，不发此 Ask） | 给牌 |
| 13 | `USE_CARD` | `MainPlayPanel` | **1 处**（`engine.cpp:1347`，`prompt="play_phase"`） | 出牌阶段主面板：① 手牌区点牌 ② **座位环点目标**（`GamePage.onSeatClicked` → `askOverlay.toggleTarget`）③ 点「确定」；「结束出牌」在用户区。★"空过"判定只认 `prompt=="play_phase"`（`isIdlePlay()`），不认数字 type |
| 14 | `USE_SKILL` | `SkillPanel` | **0 处**（预留；`option_skill_ids` 下发通道已具备，G-10；主动技当前走 type 0「是否发动」） | 主动技列表，选择后可能进入二次询问 |
| 15 | `PLAY_CARD_PINDIAN` | `AskCardPanel`（拼点） | **0 处**（★拼点在 `sgs_core` 中**未实现**，`PindianEvt` 协议已定义但无产生点） | 选一张手牌 |
| 16 | `JUDGE_REPLACE` | `AskCardPanel`（改判） | **0 处**（★原表写「1 处【鬼才】」与实现不符：`simayi.cpp:64` 注释明确"精确替换需 JUDGE_REPLACE Ask，已登记后续"，实际走 `CHOOSE_CARD` + `api_judge_replace`；本类型当前只有**消费点** `engine.cpp:1753`） | 选一张手牌替换判定牌 |
| 17 | `HERO_PICK` | **`HeroPickDialog`（4.5.8，对局页内浮层）** + `HeroPickPanel`（候选区组件） | **2 处**（主公先行 / 主公应答后其余同时，`HeroPickDialog` 承载） | 候选武将卡（大图/`heroName`/技能/势力/血量）；**回传 `chosen_indices=[候选下标]`**（`hero_candidates` 下标）；★由 QML 本地路由（`pageHosted(type)`），**普通场与 PVE 同一套** |
| 18 | `TRUSTEE_CONFIRM` | `YesNoPanel` | **0 处**（★原表写「1 处」与实现不符：`trustee.cpp` 只有**消费分支**、`query.cpp:291` 只有 `case`，全仓无任何 `ask_type = TRUSTEE_CONFIRM` 赋值 → 真实链路不可达，托管走 `0x1204` 直接下发） | 托管确认 |
| 0x40 | `MOUYI`（谋弈） | → `GenericAskPanel` | 0（S10 预留） | — |
| 0x41 | `MISSION_CHOICE`（使命技） | → `GenericAskPanel` | 0（S10 预留） | — |
| 其它 | 未知 | `GenericAskPanel` | — | 用 `options` + `min/max_choose` 通用渲染 |

★**产生点计数口径**（可复跑）：在 `examples/sanguosha_cpp_plugin/sgs_core/src/**/*.cpp` 里统计
`\.ask_type\s*=\s*AskType::X` 与 `?\s*AskType::X\s*:\s*AskType::Y` 两种构造形式（三元的两半各算一处产生点），
**不把 `== AskType::X` 比较、`case AskType::X` 分支计入**——它们是消费点。
S10 第 9 章真机取证（累计 37 局 PVE：`sgs_headless` + `SGS_LOG_ASK_OPTIONS=1`，含 3/5/8 人局）实测触发：
**0/1/2/3/4/5/6/8/10/11/13/17 共 12 型**；余下 6 型（7/12/14/15/16/18）产生点为 0，属引擎侧未实现，
非客户端缺陷；`9 RESPOND_TAO_SELF` 产生点存在（`engine.cpp:974`；重开 8 局仍未取到样本 —— 无"设置体力 /
强制濒死"调试指令，人类座位无法被强制打至濒死，登记为 **BLOCKED**，面板渲染由 Mock `SGS_MOCK_ASK=9`
与 L2 逐型判据覆盖）。


### 9.3 应答构造红线（F-36、F-37、F-38）

1. **语义 id 优先**：选牌一律用 `chosen_cards` 里的 `CardId.raw`；选目标一律用 `target_seat`。
2. **下标语义仅四处**（S10 修订，原「三处」漏计 `TRUSTEE_CONFIRM`）：`YES_NO` 的 `[0]=是` / `[]=否`；`CHOOSE_OPTIONS` 的 `option_id`；`HERO_PICK` 的 `hero_candidates` 下标；`TRUSTEE_CONFIRM` 的 `[0]=确认托管` / `[]=取消`（与 `YES_NO` 同构）。**除这四处外禁止用 `options` 下标指代业务语义**（隐藏信息场景下客户端枚举顺序可能与服务端不一致）。实现集中在 `ask_answer.js::isIndexSemantics()`，判据 `V9-6a` 按四处白名单核对。
3. **转化技必须原样回传**：选项带 `viewas_skill` 时，回传 `chosen_skill` 必须等于该值（否则服务端无法判定用哪个转化技，应答被判不生效）——对应 S5.4 与 `AskOption.viewas_skill`。
4. **多牌分组**：`group_id ≥ 1` 的选项必须整组一起提交（【丈八蛇矛】）。
5. **`ask_seq` 必须原样回传**：来自 `currentAsk.seq`；不匹配会被判 `10021`。
6. **数量约束**：提交前按 `min_choose/max_choose/target_min/target_max` 本地校验（纯数量校验，属展示约束，不是规则判断），不足时"确认"按钮禁用。★**牌数与目标数分开校验**：`CHOOSE_CARD_AND_TARGET` 的"1 张牌 + 1 个目标"绝不能用 `牌数+目标数` 去比 `max_choose`（否则 2 > 1 会让确定键永久禁用、带目标的牌根本打不出去）；多牌转化（`group_id≥1`）整组按 **1 张** 计。
7. **嵌套（`depth>0`）**：**只渲染栈顶 Ask**，并在标题行右侧显「嵌套 N」徽标；**不保留**已失效的上层面板——服务端任何时刻只受理栈顶应答，留着旧面板会诱导玩家点已经无效的选项。

### 9.4 超时与已应答（F-40）

- 收到 `askTimedOut(askSeq)`（G-03）→ 对应面板禁用 + "已超时，系统代答"。
- **应答发出即本地收起**：`GameClient::answerAsk()` 发送后立即清空 `currentAsk_`、广播空 Ask 并清 `askState_`，面板随之关闭。这是客户端**唯一允许**的本地关闭，目的是阻断重复提交（连点两次会把同一 `ask_seq` 提交两遍，服务端判 `10021`）。
- `EVT_ASK_ANSWERED`（事件 19）是**兼容路径**：服务端当前**零发送点**（全仓只有 proto 定义），客户端保留"收到即收起"的消费分支；将来服务端补发时行为不变。该契约缺口已登记（`S10_章节确认记录.md` 第 9 章附录）。
- **未应答不得自行关闭**：除"发送成功"与"事件 19"两条外，面板只能被服务端下一条 Ask 或超时事件替换，禁止本地定时器/页面切换静默关掉它。

### 9.5 验收步骤

| 编号 | 验收项 | 方法 | 通过判据 | 自动判据 / 人工项 |
|---|---|---|---|---|
| V9-1 | 全类型覆盖 | 见本节 | 借 `debug_tools`（`0x120A` 指定武将）+ 多局对局，第 9.2 表中**产生点 >0 的类型全部真实触发过**并正确渲染（逐项打勾登记）；产生点为 0 的 6 型（7/12/14/15/16/18）以「源码赋值点计数 + 消费点复核」代替，不得记为"已触发"；`9` 因无强制濒死指令登记为 BLOCKED（Mock 渲染仍须通过） | 自动 `V9-1a`…`1i`（含 20 型逐型 `ask.panel type/id/file` 日志断言 + 逐型文案断言 + 截图出图 + 幂等；**不以截图 MD5 作分派判据**——倒计时/时钟会让同型不同帧必然不同）· 人工 `M9-1` |
| V9-2 | 转化技回传 | 见本节 | 【关羽·武圣】黑杀当杀、【赵云·龙胆】、【甄姬·倾国】、【丈八蛇矛】四类转化均成功生效（服务端日志确认，无"不生效"） | 自动 `V9-2f` `V9-2i` · 人工 `M9-2` |
| V9-3 | 多牌分组 | 见本节 | 丈八蛇矛两张当杀提交成功；只选一张时确认按钮禁用 | 自动 `V9-3a` `V9-3b` · 人工 `M9-3` |
| V9-4 | 选将 | 见本节 | `HERO_PICK` 候选渲染武将名/势力/血量；回传下标正确（服务端选中 == UI 点击项） | 自动 `V9-4a`…`4d` · 人工 `M9-4` |
| V9-5 | 未知类型降级 | 见本节 | Mock 构造 `type=99` 与 `type=0x40`，`GenericAskPanel` 正确渲染 `options` 并可提交，不崩溃；选项多于视口时必须有可见滚动条（不得静默裁切） | 自动 `V9-2b` `V9-5a` `V9-5b` · 人工 `M9-5` |
| V9-6 | 下标禁用审查（人工） | 见本节 | 源码审查：除 `YES_NO`/`CHOOSE_OPTIONS`/`HERO_PICK`/`TRUSTEE_CONFIRM` 四处外，无 `chosen_indices` 使用点 | 自动 `V9-6a`…`6d` · 人工 `M9-6` |
| V9-7 | seq 与超时 | 见本节 | 提交后收到 `AnswerRsp`；超时场景面板禁用且不再产生 `10021`；应答发出即本地收起并阻断重复提交 | 自动 `V9-7a`…`7e` · 人工 `M9-7` |
| V9-8 | 数量约束 | 见本节 | `DISCARD` 未达 `min_choose` 时确认禁用；`target_max=1` 时选第二目标被拒绝 | 自动 `V9-8a`…`8c` · 人工 `M9-8` |
| V9-9 | 无 10021 | 见本节 | 一整局 GUI 对局中服务端日志**零** `10021`（非法应答） | 人工 `M9-9`（只能在真实日志里数） |
| V9-10 | QML 零规则（静态） | 见本节 | QML 目录检索 `ask_type` 数值比较、`sgs::`、`distance`、`attack_range`、卡牌 id 字面量，命中 0 | 自动 `V9-10a`…`10f` · 人工 `M9-10`（抽查） |
| V9-11 | **选将期宿主与路由** | 普通场 + PVE 各触发一次 `ASK_HERO_PICK` | `GameStartPush` 先到、`HeroPickDialog` 在 `GamePage` 内显示（旧服务端才兜底到 `HeroPickPage`）；`currentAsk` 不被 `applyStart()` 之前的任何页面吞掉；选将超时走 G-03 代答后仍能进对局；全程零新增消息号（仅 `AskPush` 字段 14–17） | 自动 `V9-2c` `V9-4a` `V9-10e` · 人工 `M9-11` |
| V9-12 | 内部枚举名不上屏 | 逐型截图 + 文案断言 | 花色显示「黑桃/红桃/梅花/方块」（不是 `SPADE/HEART/…`）；`AskCardPanel` 不直拼 `suitName` | 自动 `V9-12a` `V9-12b` · 人工 `M9-12` |

★V9-6 的「下标语义」由 V9-3 第 2 条的**三处**扩为**四处**：`TRUSTEE_CONFIRM`（type=18）回传同为 `chosen_indices=[0]/[]`（与 `YES_NO` 同构），实现与判据 `V9-6a` 按四处白名单核对；本表与 9.3 第 2 条同步。

★本章的自动化判据与人工项逐条对应表见客户端仓库 `examples/sanguosha_client/docs/S10_ch9_测试与验收.md`（L1 50 项 / L2 67 项 / 人工项 M9-1…M9-12）。


---

## 10. 事件表现与战报（F-41…F-43）

### 10.1 事件 → 表现映射表（F-41）

`EventFxLayer` 消费 `eventPushed(evt)`（字段 `seq/evt/seat/target/value/card/skill/reason`），按 `evt` 码映射：

| evt | 事件 | 表现 |
|---|---|---|
| 1 | `TURN_CHANGE` | 回合高亮转移 + 轻动画 |
| 2 | `PHASE_CHANGE` | 阶段指示前进；`skill` 非空时提示"由【X】跳过" |
| 3 | `CARD_MOVE` | 牌堆/弃牌堆**本次移动张数**变化；本人手牌增删动画；★`to_area=PROCESSING` 进处理区牌位、`from_area=PROCESSING` 触发处理区结算变暗与淡出（10.3.5） |
| 4 | `CARD_USE` | 中央处理区展示被使用牌（`CardFrame`）+ 来源→目标连线；牌位进入 `ENTER` 态（10.3.5）。★**真机主路径不是本码**：服务端 `evt_code_of()` 无 `UseCard` 分支（落 `default` → `EVT_MESSAGE`），且 `EventType::UseCard` 只在【流离】改指时构造（`engine.cpp:4022`）；真机每一次「使用牌」是 `CARD_MOVE(HAND→PROCESSING, reason=use_card)`（`engine.cpp:2301`）。故表现层三条都要接 `reason=use_card`：中央区五态（`StageModel`）、牌名字效（`CardUseFx.playName`）、战报/音效（`i18n.battleLine` / `audio_map.forEvent`） |
| 5 | `DAMAGE` | 目标红闪 + 血条减少 + `-N` 飘字；`damage_property`（火/雷）用色相区分（S10 军争） |
| 6 | `HP_CHANGE` | 血条数值变化 |
| 7 | `RECOVER` | 绿色 `+N` 飘字 |
| 8 | `DYING` | 濒死态（座位描边闪烁 + 求桃提示） |
| 9 | `DEATH` | 座位置灰（`opacity→0.55`）+ 座位**上方**「阵亡 · 身份」暗色标签（`Math.max(0, seatY − 32dp)`，避免压在血条/徽章行）+ `RoleBadge` 翻转亮明（90ms 收 → 换字 → 90ms 放）；`reason="punish"` 时奖惩两步连播 |
| 10 | `JUDGE` | 判定区翻牌 + 成功/失败提示 |
| 11 | `PINDIAN` | 双方拼点牌展示 + 胜负 |
| 12 | `SKILL_FIRE` | 技能名飘字（用 `skill` 名，可经 `hero_db`/`skill_rows` 取中文名） |
| 13 | `CHAINS` | 横置/重置标记切换 |
| 14 | `FLIP` | 翻面标记切换 |
| 15 | `MARK_CHANGE` | 标记数量变化（S10 用） |
| 16 | `EQUIP_CHANGE` | 装备槽增减动画 |
| 17 | `KINGDOM_CHANGE` | 势力徽由 `RoleBadge` 读座位快照自动换色（表现层不重绘颜色）；表现层只给该座位一次金色脉冲（`TurnFx`），保证"事件到了有反馈"。★不在这里画"颜色过渡"——势力色是快照派生值，重复渲染会与快照打架 |
| 18 | `CARD_SHOWN` | 展示牌浮层 |
| 19 | `ASK_ANSWERED` | 关闭对应 Ask 面板 |
| 20 | `MESSAGE` | **进战报**（`js/i18n.js::msgIdMap` 转中文；`round_start` 另更新轮次角标，权威轮次取 `evt.value`）。★不弹 Toast：对局中 `msg_id` 密度高（每回合多个），弹窗会盖住牌桌，且与 10.4「软告警」的提示语义混淆 |
| 21 | `GAME_START` | **开局揭晓**：本人身份翻牌 + 主公金徽 + 胜利条件 + 武将逐个翻亮 + 起始 4 手牌飞入（4.5.8 / 10.3.1）；同时在中央区顶部弹一次性文字提示「**您当前的身份是〈主公/忠臣/反贼/内奸〉**」（`sgs.identityHint`，3.6s 淡出），不把身份只压在座位卡小徽章上 |

**映射表以数据驱动实现**（`EventFxLayer` 内 `evt → 处理函数` 的映射对象），新增事件码时只需加一项；未登记的 evt 码**忽略且不报错**（向后兼容）。

**落地口径（2026-11-17 实测，`qml/fx/FxRegistry.qml`）**

| 项 | 规定 |
|---|---|
| 注册表 | `FxRegistry`（`QtObject`）持有 `property var handlers: ({})`，键 = 事件码字符串（`Number → String`，避免 `QVariant` 的 int/string 混键）；值 = `function(em)` |
| 唯一分派入口 | `dispatch(code, em)`：未登记 → 返回 `false`（调用方据此 `ignoredCount += 1`，**不抛错、不弹提示**）；已登记 → 调用后返回 `true` |
| ★签名红线 | 处理函数**只有 `em` 一个形参**，由 `EventFxLayer` 实例的方法承担（表现态直接读写该实例）。**禁止**写成 `function(host, em)` 再 `fn(host, em)` —— 实测这样每个 handler 拿到的第一个参数是 `host`，`Number(em.seat)` 恒 `NaN`，表现层进入「**零报错、队列/战报/音频全正常、但什么都不画**」的假绿状态，是最难发现的一类缺陷 |
| 自检属性 | `count`（已登记码数，必须 = 21，判据 V10-2a）、`codes()`（升序码表，核对 1..21 无空洞）、`has(code)` |
| 重复登记 | 同一码覆盖（幂等），便于组件重建后重新登记 |
| 21 码全覆盖 | 1..21 全部登记，与上表逐行对应；`evt=21 GAME_START` 亦走注册表，不特殊分支 |

**逐行落地核对（2026-11-17 三次审查，共 11 处「表里写了但代码没做」已补齐）**

> 这 11 处都不报错、不影响任何门禁，只有逐行对照 + 人眼看截图才会发现——属最容易被
> 「脚本全绿」掩盖的一类。每条都补了静态判据（`C10-18a…s`），并做了反向验证
> （改坏 → 判据必须 FAIL）。

| # | 表内要求 | 补齐前 | 现落点 | 判据 |
|---|---|---|---|---|
| 1 | 第 5 行「目标红闪」 | 只有 `−N` 飘字，座位本体零反馈 | `DamageFx.playDamage()` → `FxSeatFlash.flash(...)`，色相随火/雷 | C10-18a |
| 2 | 10.3.1 摸牌②「逐张飞行」 | 摸 4 张只飞 1 张牌背（注释承诺 60ms 错位但没排队） | `CardMoveFx` 待飞队列 + 60ms 节拍，最多 3 张，其余只计数 | C10-18b |
| 3 | 10.3.4 B 表「逐牌类字效」 | 所有牌一律 `mode="impact"`，杀/闪/桃画面一样 | `CardUseFx._modeOf()`：闪=slide / 桃·酒=floatUp / 无懈=wave / 杀=impact | C10-18c |
| 4 | 10.3.1 摸牌②「新牌 200ms 高亮描边」 | 手牌区无任何新牌标记 | `HandArea` 按张数增量定位新牌下标，只对新牌闪 200ms 金边（首次填充不闪） | C10-18d |
| 5 | 第 21 行「胜利条件 + 武将逐个翻亮」 | 只有本人身份 + 主公提示 | `HeroRevealFx` 增胜利条件行 + 按座位序 120ms 一格闪金边飘武将名 | C10-18e |
| 6 | 第 12 行「用 skill 名」 | 中央区角标显示英文 id（如 `wusheng 发动`） | `StageModel.onEvent(em, resolve, skillName)` → 查不到中文就不写技能名 | C10-18f |
| 7 | 10.3.5 ENTER「同批多张错位 60ms」 | 全部同帧出现 | `StageModel.pushBase` + `StageScene` 每张 `60×index` 延迟入场（老牌不重播） | C10-18g |
| 8 | 第 8 行「座位描边闪烁」+ 10.3.1 ⑤「桃形碎裂」 | 只有全屏边缘呼吸；放弃求桃直接跳阵亡 | `DyingTaoFx` 钉住濒死座位描边呼吸；`stopWith(true)` 播桃形放大淡出 | C10-18h |
| 9 | 4.5.8 第 6 条「胜利条件」文案 | 无文案源 | `js/i18n.js::winConditionMap`（主/忠/反/内 4 条）+ `winCondition()` | C10-18i |
| 10 | 10.3.5 布局「牌位显示牌面（牌名 + **花色点数**）」 | 花色点数只靠页面 `resolveStageCard()`，而它**只查本人手牌** → 别人打出的牌查不到，整张牌退化成「?」（8 人局里处理区基本看不到牌面；Mock 侧同为「?」却门禁全绿） | C++ 从静态牌库补 `cardSuit/cardRank/cardType`（与 `cardCode/cardNameCn` 同批、同条件 code 3/4/10/16）；`StageModel._descOf()` 消费这三个键；Mock 假事件镜像同键名（`mockCardRaw()` 取真实牌 id，不再填 `200+seq` 这类查不到的 id） | C10-18r / C10-18s |
| 11 | 第 21 行「开局揭晓」面板可读性 | 面板底色 `opacity: 0.88`，背后的座位牌（`zhuyun`/`simayi` 等 hero id）透上来，与「主公 · 一号位」两行字咬在一起 | `HeroRevealFx` 面板底色改 `opacity: 1.0`（揭晓是 1.8s 一次性横幅，遮住中央区可接受，读不清不可接受） | C10-18q |

**未按字面实现的 3 处（已在本节逐条写明理由，属「改方案书」而非「改代码」）**

| 表内原写法 | 实际 | 理由 |
|---|---|---|
| 第 20 行「系统消息 Toast」 | 进战报（`msgIdMap`）+ 轮次角标 | 对局中 `msg_id` 密度高，弹窗盖牌桌，且与 10.4 软告警混淆 |
| 第 17 行「势力色切换」 | 势力徽读快照自动换色 + 座位脉冲 | 势力色是快照派生值，表现层重复渲染会与快照打架 |
| 10.3.1「横置带 90° 旋转过渡」 | 标记瞬时切换 + 描边闪 + 飘字 | 旋转座位卡与相邻座位视觉重叠，违反 8.1.1 基准表零改动 |

**事件码真机触达性普查（2026-11-17，`session.cpp::evt_code_of` + `sgs_core` 产生点）**

> 为什么必须查：Mock 每 21 条把所有码推一遍，L2 全绿；但**真机只发服务端真的会产生的码**。
> 只验证 Mock 等于只验证"客户端能演"，不验证"服务端会发"——这是本章最容易误判的地方。

| evt | 服务端产生点 | 真机可触达 | 说明 |
|---|---|---|---|
| 1 / 2 / 3 / 5 / 8 / 9 / 10 / 12 / 13 / 14 / 21 | `engine.cpp` 多处 | ✅ | 正常对局必然出现 |
| 6 `HP_CHANGE` | `EventType::ReduceHp` / `LoseHp` | ✅（减上限时） | `evt_code_of` 有 `ReduceHp` 映射；`LoseHp` 落 default |
| 7 `RECOVER` | `EventType::RecoverHp`（`engine.cpp:1974/2528`） | ✅ | 出桃/回血必现 |
| 11 `PINDIAN` | `EventType::Pindian` 映射存在，但**全仓无构造点** | ❌ | 服务端未实现拼点（S-3），UI 预留 |
| 16 `EQUIP_CHANGE` | `EventType::Equip`（`engine.cpp:1202`） | ✅ | 装备/换装 |
| 17 `KINGDOM_CHANGE` | `EventType::KingdomChange` 映射存在，无构造点 | ❌ | 标准包无势力变更技能 |
| 15 / 18 / 19 / 20 | 映射表里**没有**对应 `case` | ⚠️ 20 有（default 兜底） | 15/18/19 全仓无产生点：`MARK_CHANGE` 走座位快照、`CARD_SHOWN` 由 `ASK_CHOOSE_CARD.options` 承载、`ASK_ANSWERED` 由 `currentAsk` 清空替代 |

**结论**：真机可触达 15 个码（1/2/3/5/6/7/8/9/10/12/13/14/16/20/21）；
4 号只在【流离】触发（主路径见上表第 4 行）；11/15/17/18/19 需服务端补产生点，
已登记为待办 **S-6**（不阻塞本章：客户端解码与表现件全部就绪，服务端补上即生效）。

### 10.2 战报（F-42）—— 由客户端本地生成

- **源码事实**：服务端 `GameSession::send_game_log_push()`（`src/game/session.cpp:552`）已实现但**全仓零调用点** —— `0x1112 GameLogPush` 当前**不推送**。客户端 `onGameLogPush()` / `ChatListModel::appendBattleLog()` 链路保持完好，将来服务端补发即可直连消费。
- **本期实现（10.2 方案 B）**：由 `EventFxLayer` 在播放事件时同步生成一行中文战报（复用 2.5 的 `i18n.js` + 座位/牌名拼接）。★属**展示层文案生成**，不是规则判断，不违反解耦红线；唯一输入是事件码与事件字段，保证与服务端口径一致。⚠️**前置**：`EVT_MESSAGE`(20) 的非 `round_start` 播报当前被 `decode_event` 丢弃（2.7 C-02），补上后系统播报可直接进框；未补时仍可由 `EVT_*` 本地拼文案，不阻塞。
- **将来切换方案 A**（服务端在结算点补发 `send_game_log_push`）时，改为消费 `GameLogPush`，`ChatListModel` 入口不变，**UI 零改动**。
- 服务端补发登记为待办 **S-5**（见 14.7）。
- 展示：**右侧聊天区域上半框**（`BattleLogPanel`，见 5.5 / 5.5.2），最多 500 行（`kMaxRows`），按 `seq` 顺序；`kind=BattleLog` 与聊天/系统消息视觉区分（左侧色条 + 无昵称前缀）。

**方案 B 落地口径（2026-11-17 实测）**

| 项 | 规定 |
|---|---|
| 生成点 | `EventFxLayer::_writeBattleLog(em)`，在**事件出队播放的同一拍**内产出，保证战报顺序与表现顺序天然一致（同一 `seq` 队列，不另建计时器） |
| 文案唯一出处 | `js/i18n.js::battleLine(em, ctx)`（纯函数，输入只有事件码 + 事件字段 + 座位/牌名/技能名查表），`EventFxLayer` **只决定"什么时候写"**，不自己拼中文 |
| 同批折叠 | `reason="punish"`（死亡奖惩）逐张 `CARD_MOVE` 会连刷 N 行，用 `punishOpen` 闸门折叠为一行；这是**展示层去重**，不改事件本身 |
| 下发通路 | 信号 `battleLog(text)` → 页面 `BattleLogPanel.appendBattleLog()`，`kind=BattleLog` |
| 取证 | `SGS_DEBUG=1` / `--debug` 时逐行打 `fx.battleLog=<中文行>`，L2 据此断言"真生成中文战报"（V10-R2a），不靠肉眼看截图 |
| 不变量 | 零规则：不读 `state_`、不调 `Query`、不改 `currentAsk`、不影响 `state_fp`、不进录像 |

### 10.3 身份局核心流程的界面组织

**核心结论**：摸牌、弃牌、出牌、拿牌、拼点、判定这些"游戏流程"**不是各自独立的界面**，而是统一由 **`EventFxLayer`（事件表现层）消费 `eventPushed`** 驱动的一套"表演"。**唯一例外**是需要玩家输入的部分，那属于第 9 章的 Ask 面板。

这条分界必须严守：**凡服务端已决定结果的（摸了几张、谁掉多少血、判定中不中）→ 走 `EventFxLayer` 纯表现；凡需要玩家表态的（出不出牌、弃哪张、选哪个选项）→ 走 Ask 面板。** 二者不得混用，否则会出现"界面上有按钮但点了无效"或"该点的时候没有按钮"。

#### 10.3.1 流程 → 界面映射表

| 游戏流程 | 服务端下发 | 界面表现（表现层） | 需要玩家输入的部分（Ask 面板） | 落位文件 |
|---|---|---|---|---|
| **回合开始 / 转移** | `EVT_TURN_CHANGE`(1) + `turnChanged(turnSeat)` | `TurnRing` 高亮转移到 `to_seat` + **该座位 `SeatTurnStrip` 点亮（阶段文字光效 + 倒计时条重置为满）**；中央区提示"轮到 X 号位"；本人额外播「你的回合」横幅（8.6.1） | — | `qml/fx/TurnFx.qml` + `components/SeatUnit.qml`（内含 `PhaseGlowLabel` + `SeatTimerBar`，8.2.4） |
| **阶段推进** | `EVT_PHASE_CHANGE`(2) + `phaseChanged(phaseId)` | **座位 `PhaseGlowLabel` 切中文阶段名 + 240ms 光效入场 + `SeatTimerBar` 重置**；中央区 `PhaseIndicator` 六段前进；`skill` 非空时额外提示"【X】跳过该阶段" | — | `qml/fx/PhaseFx.qml` + `components/SeatUnit.qml`（内含 `PhaseGlowLabel` + `SeatTimerBar`，8.2.4） |
| **摸牌** | `EVT_CARD_MOVE`(3) `from=DECK(0) to=HAND(3)` | ① 本次摸 N 张（**不写总量**）；② **仅本人**：`cards[]` 非空 → 逐张从牌堆位"飞行"到手牌区（`CardFlyAnim`），手牌区插入新牌（新牌有 200ms 高亮描边）；③ **他人**：只显示 `handCount` +1 与"摸 N 张"飘字 | — | `qml/fx/CardMoveFx.qml` |
| **弃牌** | `EVT_CARD_MOVE`(3) `to=DISCARD(1)` + `ASK_DISCARD`(5) | 本次弃 N 张（**不写总量**）；本人手牌移除动画飞向弃牌堆；中央区"X 号位弃置 N 张牌" | **`DiscardPanel`**：多选手牌至 `min_choose`（`min_choose` 来自 Ask，UI 不计算该弃几张） | `ask/DiscardPanel.qml` |
| **出牌（使用牌）** | `EVT_CARD_USE`(4) | 中央区：`CardFrame` 牌位在 `stage` 展示（`ENTER` 态，10.3.5 五态驱动）；目标座位逐个描边闪 + 来源→目标实线箭头（10.3.4 A）；`view_as_skill` 非空时角标显示"视为【X】"。★牌位**留驻到 `RESOLVED`/`DISCARD`**，不为每个目标单独飞一张牌（多目标会同时出现 N 张同名牌，与源牌混淆） | **`MainPlayPanel`**（`ASK_USE_CARD`）：选手牌 → 选目标 → 确认 / 结束出牌 | `qml/fx/CardUseFx.qml` + `ask/MainPlayPanel.qml` |
| **响应（杀/闪/桃/无懈）** | 各 `RESPOND_*` Ask + `EVT_ASK_ANSWERED`(19)（★**基线 `decode_event` 未解 19 号，属 2.7 C-01**；未补时由 `currentAsk` 清空 + `EVT_CARD_USE` 降级触发） | 中央区展示"X 号位对 Y 号位使用【杀】，等待响应"；响应牌出现即飞入中央 | 各 `RespondPanel`（见 9.2） | `ask/RespondPanel.qml` |
| **顺手牵羊 / 过河拆桥（拿牌/拆牌）** | `EVT_CARD_MOVE`(3) `from=HAND(3)/EQUIP(4) from_seat=A to_seat=B`，`reason=steal/gain` | **★关键**：必须在中央区演出"**A → B**"的方向性连线（带箭头的 `Path` 动画），并附文本"【顺手牵羊】A 获得 B 的一张手牌"；仅凭 `handCount` 变化玩家根本看不出发生了什么 | `ASK_CHOOSE_CARD_AND_TARGET`（选哪张 + 选谁） | `qml/fx/CardMoveFx.qml`（`reason` 驱动文案与方向箭头） |
| **装备 / 换装** | `EVT_EQUIP_CHANGE`(16)（`slot` 明确） | 装备槽位替换动画；`old_equip` 飞向弃牌堆；武器槽更新攻击范围 | — | `qml/fx/EquipFx.qml` |
| **判定（乐不思蜀/闪电/八卦阵）** | `EVT_JUDGE`(10) | 判定区牌位由 `JudgeMark` / 座位快照刷新（表现层不重复绘牌）；中央区做「✓/✗ + 判定牌名」翻牌字效（`FontFx.mode="flip"`，`em.value` 决定成败）；`em.target = retrial_by_seat >= 0` 时追加「被 X 号位 改判」 | `ASK_JUDGE_REPLACE`（改判：选一张手牌） | `qml/fx/JudgeFx.qml` |
| **拼点** | `EVT_PINDIAN`(11) | 双方各出一张牌 → 中央并排展示 `card_a`/`card_b` → 比大小 → 赢家高亮 + "X 号位拼点获胜" | ★**服务端未实现**（`sgs_core` 无 pindian 代码），UI 按协议预留 `PindianFx.qml`，本期不验收 | `qml/fx/PindianFx.qml`（预留） |
| **伤害 / 回复 / 濒死 / 阵亡** | `EVT_DAMAGE`(5)/`RECOVER`(7)/`DYING`(8)/`DEATH`(9) | 伤害：`−N` 红字飘 + 目标红闪 + 血条减格（属性色见 3.8.1）；回复：`+N` 绿字；濒死：座位描边闪烁 + 全屏边缘暗红呼吸；阵亡：座位置灰 + **身份亮明动画** | `RESPOND_TAO_SELF/OTHER`（求桃） | `qml/fx/DamageFx.qml` 等 |
| **技能发动** | `EVT_SKILL_FIRE`(12) | 中央区技能名飘字（`skill_id` → 中文，查 `skill_rows()`）+ 来源座位→目标座位连线；`costs[]` 非空时展示消耗的牌 | 触发型技能走 `YES_NO` | `qml/fx/SkillFx.qml` |
| **观星（牌堆顶排序）** | `ASK_CHOOSE_OPTIONS`（`to_top/to_bottom`，G-09）+ `api_reorder_deck` | ★**需要专用界面**：展示牌堆顶 N 张（`CardShownEvt` 或 Ask 的 `options`），玩家调整顺序后提交。选项下发已具备（G-09）；**专用 `ReorderDeckPanel` 排期 S10.1，本期用 `GenericAskPanel` 占位** | `ASK_CHOOSE_OPTIONS` | `ask/ReorderDeckPanel.qml`（S10.1） |
| **横置/翻面/连环** | `EVT_CHAINS`(13)/`FLIP`(14) | 座位标记瞬时切换（`StatusMarks` 读快照自绘）+ 座位描边闪 + 「进入横置 / 解除横置」飘字。★不做 90° 旋转：旋转座位卡会与相邻座位视觉重叠，违反 8.1.1 基准表「零改动/不越界」 | — | `components/StatusMarks.qml` |
| **五谷丰登 / 展示牌** | `EVT_CARD_SHOWN`(18) | 中央区卡牌阵列浮层（`cards[]`），"X 号位展示 N 张牌" | `ASK_CHOOSE_CARD`（选一张） | `qml/fx/CardShownFx.qml` |
| **★开局：选将与身份揭晓** | `GameStartPush` → 主公 `AskPush(type=17)` → 其余同时 `AskPush(type=17)` → `EVT_GAME_START`(21) | 匹配页演完 AI 加入后直接进 `GamePage`：先见「主公正在选将…」，再弹 **`HeroPickDialog`（4.5.8，不压暗桌面）**；本人选完显示「等待其他玩家选将…」，全员选完同时亮出武将并播**开局揭晓**（本人身份翻牌 + 主公金徽 + 胜利条件 + 起始 4 手牌飞入）+ 顶部文字提示「您当前的身份是…」 | `HeroPickPanel` 回传 `indices`；AI 座位由服务端自动选将（选将 2–3s 随机、按座位并行，出牌 1–3s 随机），UI 只显占位/等待态 | `qml/components/HeroPickDialog.qml` + `qml/fx/HeroRevealFx.qml` |
| **★濒死求桃（专属动画）** | `EVT_DYING`(8) → 逐个 `RESPOND_TAO_SELF/OTHER`(9/10) → `EVT_RECOVER`(7) 或 `EVT_DEATH`(9) | 五步序列：① 全屏边缘暗红渐晕 + 濒死座位朱红呼吸；② 中央「X 号位濒死 · 求桃」书法字 + 桃形光标脉动；③ 每个被询问者一条金色求桃指示线；④ 出【桃】→ 桃沿线飞入 + 血条回格 + `+1` 绿飘字；⑤ 全员放弃 → 桃形碎裂 → `DeathFx` 接阵亡亮身份。**不显示求桃顺序表**（服务端不下发 `dying_.order`），只显当前被询问者 | `RespondPanel`（桃/酒/不救） | `qml/fx/DyingTaoFx.qml` + `TargetLineLayer.qml` |

**★事件解码覆盖核对（第 2 章已收口，程序员必读）**

服务端 `codec/game.hpp` 定义 **21 个事件码**（`EVT_TURN_CHANGE`(1) … `EVT_GAME_START`(21)），上表全部给了 UI 落位。基线 `game_client.cpp::decode_event()` 只实现 15 个 `case`、其余落 `default: return false`（整条事件连 `state_->apply_event(e)` 与 `emit eventPushed(em)` 都不执行）；✅ **第 2 章 C-01 已补齐 `case 8/10/11/15/18/19`，现为 1..21 全放行**，L1 静态验收 V2-20 全绿，`MockGameClient` 同步 1..21 码等价假事件。UI 侧仍须保留「未登记码忽略且不报错」的容错纪律（10.3.2 第 2 条），但该纪律现在只兜**未来新增的未知码**，不再是本章的缺口：

| 事件码 | 第 2 章状态 | 受影响的 UI | 数据缺失时的 UI 容错（非本章缺口） |
|---|---|---|---|
| `EVT_DYING`(8) | ✅ 已放行 | 濒死求桃五步序列（3.7.2 / 10.3.1） | 由 `RESPOND_TAO_SELF/OTHER` Ask 面板 + `currentAsk.prompt` 触发「濒死」态，不播全屏渐晕 |
| `EVT_JUDGE`(10) | ✅ 已放行 | 判定翻牌 / 八卦 ☰ / 改判角标（10.3.1 / 3.7.2） | 由 `ASK_JUDGE_REPLACE` 与 `EVT_CARD_MOVE(reason=judge_replace)` 近似；判定牌翻出动画降级为静态显隐 |
| `EVT_PINDIAN`(11) | ✅ 已放行 | `PindianFx.qml` 预留（10.3.6，服务端本就无产生点） | 无影响（S-3） |
| `EVT_MARK_CHANGE`(15) | ✅ 已放行 | 技能标记增减动画（8.10.4） | 标记由 `selfSeatInfo.marks` 快照刷出，不播增减动画 |
| `EVT_CARD_SHOWN`(18) | ✅ 已放行 | 五谷丰登卡牌阵列（10.3.1 / 10.3.6） | 由 `ASK_CHOOSE_CARD` 的 `options[].card` 直接渲染，不播「展示 N 张」横幅 |
| `EVT_ASK_ANSWERED`(19) | ✅ 已放行 | 响应牌飞入、【闪】字效、技能 chip 发动脉冲、10.3.5 `RESPONSE` 态、8.2.4 计时条归零 | 由 `currentAsk` 清空 + `EVT_CARD_USE`(4) / `EVT_CARD_MOVE`(3) 近似；条由 `TURN_CHANGE`/`PHASE_CHANGE` 归零 |

另：✅ **`EVT_MESSAGE`(20) 已全放行**（C-02/C-05），18 个 `msg_id` 全部产生 `eventPushed(em)` 且 `em.msgId` / `em.args` 透出，只有 `round_start` 把 `args[0]` 转成 `evt.value` 轮次；上表中「本人回合横幅」「阶段推进」「开局揭晓字幕」仍统一由 `EVT_TURN_CHANGE`(1) / `EVT_PHASE_CHANGE`(2) / `EVT_GAME_START`(21) + `turnSeat`/`phaseId` 驱动（不依赖 `msg_id`），但战报 / 系统播报现在可以直接消费 `msgIdMap`（2.5）。✅ **`EVT_CARD_USE`(4) 的 `targets[]` 已全量解析**（C-03），`em` 另透出 `costs` / `cards` / `fromArea` / `toArea`；但真机普通出牌走 `CARD_MOVE(reason=use_card)` 且不带 `targets[]`，故「他人出牌分叉线全量化」仍需服务端补键（登记 S-7，见 10.3.4 A）。

#### 10.3.2 `EventFxLayer` 的实现约束（解耦红线）

1. **纯消费**：`EventFxLayer` **只读** `eventPushed(evt)` 的 `seq/evt/seat/target/value/card/skill/reason`（基线 8 键）+ 按 2.7 C-02/C-03 补齐后追加的 `msgId/args/from/to/cards/targets/costs`（**键全集以附录 A.1 为准**）；**不读 `state_`、不调用 `Query`、不推演任何规则**。★新增键一律走「同函数内多填 `QVariantMap`」，不新增属性 / 信号 / 协议字段。
2. **映射表驱动**：`evt → 处理函数` 用 JS 对象注册（`FxRegistry`），新增事件码只加一项；未登记码**忽略且不报错**。
3. **动效层隔离**：`EventFxLayer` 置于独立 `Item`（`z` 值高于座位层、低于 Ask 面板层），`enabled: false`（不吃鼠标事件）。
4. **队列串行**：事件按 `seq` 顺序入队播放，播放中不阻塞后续 Ask（Ask 面板永远可交互）；队列上限 32，超出丢弃最旧的（防止断线重连 `recent_events` 一次性涌入卡死）。
5. **减少动效开关**：`SgsTheme.reduceMotion` 开启时只做状态变更、跳过飞行动画。
6. **音频挂接（3.9 / 10.5）**：音频由 `SgsAudio` 单例消费**同一条** `evt → audioId` 映射，随事件队列串行触发；fx 层不直接创建播放器、不因为音频失败而丢弃事件。`reduceMotion` 不影响音频，`muteAll` 时仍完成 id 解析与字幕。

**落地口径补充（2026-11-17 实测）**

| # | 规定 | 落点 / 判据 |
|---|---|---|
| 7 | **注册表签名**：`FxRegistry.dispatch(code, em)`，handler 形参**只有 `em`**（见 10.1 签名红线的假绿教训）；未登记返回 `false` 而非抛错 | 10.1 落地口径表 / V10-2b |
| 8 | **逐事件打点**：`SGS_DEBUG=1` 或 `--debug` 时，`_play()` 为每个出队事件打一行 `fx.play evt=<码> seq=<n> ok=<0/1>`（`ok=1` 表示注册表命中）。非调试模式**零输出**，不给正常对局刷屏。这是「队列不吞事件」的唯一活证据——只断言"代码里有队列"是假绿 | `EventFxLayer.traceEvents` / V10-R1a |
| 9 | **特效落点打点**：飘字 / 阵亡标签额外打 `fx.damage.float seat=.. text=.. at=x,y slot=x,y WxH`、`fx.chains.float seat=.. text=.. at=x,y rect=..` 与 `fx.death.tag / fx.death.state seat=.. at=.. WxH`，用于判定"看不见"是**没画**还是**画在屏外/采样错过**（本轮三次误判均由此定位，见 10.6 D10-13 / D10-23） | `DamageFx.trace` / `ChainsFx` / `DeathFx.trace` / V10-R1e |
| 10 | **慢放诊断**：`--shot-hold-fx` 把全部动效时长 ×8（`SgsTheme.holdScale`），用于截图/肉眼核对 600ms 级动效；**慢放只放大时长，不改任何几何与终态** | `main.qml` 写入 `SgsTheme.holdScale=8` + 打 `theme.holdScale=8` / V10-15 |

#### 10.3.3 文件落位（`qml/fx/` 目录）

```
apps/sgs_qt/qml/
├── fx/                            # ★新增：事件表现层（纯表现，零规则）
│   ├── EventFxLayer.qml           # 事件队列 + 分派（读 eventPushed）+ 战报生成 + 音频挂接
│   ├── FxRegistry.qml             # evt 码 → 处理函数 的注册表（dispatch(code, em)；新增事件只加一项）
│   ├── FontFx.qml                 # 字体特效动画通用组件（3.7，替代一切特效位图）
│   ├── FxFloatSlot.qml            # ★通用「座位上方飘字」槽位（伤害/回复/技能/拼点/判定共用，10.3.4）
│   ├── FxCardSlot.qml             # ★通用「展示一张牌」槽位（EVT_CARD_SHOWN 18 / 拼点 / 判定共用）
│   ├── FxSeatFlash.qml            # ★座位边框一次性闪烁（被使用 / 被伤害 / 被回复共用）
│   ├── CardFlyAnim.qml            # 通用"卡牌飞行"动画（牌堆↔手牌↔弃牌↔中央↔座位）
│   ├── CardMoveFx.qml             # EVT_CARD_MOVE：摸牌/弃牌/顺手牵羊/过河拆桥（reason 驱动）
│   ├── CardUseFx.qml              # EVT_CARD_USE：出牌表演
│   ├── DamageFx.qml               # EVT_DAMAGE/RECOVER/HP_CHANGE：飘字与血条联动
│   ├── DeathFx.qml                # EVT_DYING/DEATH：濒死与阵亡（含身份亮明）
│   ├── DyingTaoFx.qml             # 濒死求桃五步序列（3.7.2 / 10.3.1）
│   ├── JudgeFx.qml                # EVT_JUDGE：判定翻牌与成败
│   ├── PindianFx.qml              # EVT_PINDIAN：拼点（★预留，服务端未实现）
│   ├── SkillFx.qml                # EVT_SKILL_FIRE：技能名飘字与连线
│   ├── EquipFx.qml                # EVT_EQUIP_CHANGE：装备槽替换
│   ├── CardShownFx.qml            # EVT_CARD_SHOWN：展示牌浮层（五谷丰登等）
│   ├── ChainsFx.qml               # EVT_CHAINS(13)/FLIP(14)：横置/翻面标记变化瞬时提示
│   ├── TurnFx.qml                 # EVT_TURN_CHANGE：回合高亮转移
│   ├── PhaseFx.qml                # EVT_PHASE_CHANGE：阶段前进
│   ├── TurnBannerFx.qml           # 本人回合横幅「你的回合 · 出牌阶段」（8.6.1）
│   ├── HeroRevealFx.qml           # 身份/武将揭晓翻牌（4.5.8 / EVT_GAME_START 21）
│   ├── AoeFx.qml                  # 南蛮/万箭/桃园/五谷 的群体结算队列（8.11.6）
│   ├── TargetLineLayer.qml        # ★官方出牌指示线层（草稿虚线/实线箭头/多目标分叉/求桃线，8.9 / 10.3.4）
│   ├── StageScene.qml             # ★中央表演区静态布局（出牌位/展示位/目标位 + 牌堆位/弃牌位）
│   ├── StageModel.qml             # ★中央处理区牌位本地状态机（10.3.5，纯 QML 展示态）
│   └── ProcessingCard.qml         # ★处理区牌位 CardFrame（ENTER/ACTIVE/RESPONSE/RESOLVED/DISCARD 五态）
├── components/                    # 业务组件（无动画逻辑，只负责"长什么样"）
│   ├── SeatUnit.qml  SeatRing.qml  SeatCard.qml  HpBar.qml  CountdownBar.qml
│   ├── RoleBadge.qml  JudgeMark.qml  EquipSlotView.qml  StatusMarks.qml
│   ├── PhaseIndicator.qml  PhaseGlowLabel.qml  CardFrame.qml  CardBack.qml
│   ├── SuitRankTag.qml  SeatTimerBar.qml  PlayTimerBar.qml  HandArea.qml
│   ├── TargetHighlight.qml  TurnRing.qml                          # ★新增（8.1.1 / 10.3.4）
│   ├── SkillTooltip.qml           # 技能描述浮层（8.10）
│   ├── HeroSilhouette.qml         # 武将剪影底层（3.5：剪影在下、图在上）
│   ├── MyHeroFrame.qml            # 本人武将框（8.1.1）
│   └── HeroDetailCard.qml  ArenaSoonPanel.qml
│   # ★`TargetLineLayer.qml` 实际位于 `fx/`（10.3.4 指示线层），**不在** `components/`；
│   #   本节只背书本章新增文件，`components/` 其余条目以实际目录为准
├── ask/                            # ★ Ask 面板族（第 9 章：面板工厂 + 应答红线）
│   ├── ask_answer.js              # 唯一映射表（PANELS）+ 唯一应答 payload 构造（buildAnswer）
│   ├── AskPanelFactory.qml        # Loader 按 type 分派（未登记 → GenericAskPanel）
│   ├── AskPanelBase.qml           # 公共骨架：提示语 / 已选计数 / 嵌套层级（不含确定·取消）
│   ├── YesNoPanel.qml  AskOptionsPanel.qml  AskCardPanel.qml
│   ├── AskTargetPanel.qml  AskCardTargetPanel.qml  DiscardPanel.qml
│   ├── RespondPanel.qml  MainPlayPanel.qml  SkillPanel.qml（预留）
│   ├── HeroPickPanel.qml  GenericAskPanel.qml
│   └── ReorderDeckPanel.qml       # ★观星专用（S10.1 启用，尚未创建）
├── panels/
│   ├── AskOverlay.qml             # ★只做宿主（几何 / 遮罩 / 选中态 / 提交），不承载任何面板内容
│   ├── InfoCardLayer.qml  …（各业务面板）
│   # ★对战记录框（方案书称 `BattleLogPanel`）实际由 `pages/GamePage.qml` 内联渲染
│   #   （`objectName: "sgs.battleLog"，绑 `ChatListModel`），不单独成文件。
│   └── overlays/                  # ★非 Ask 的浮层（设置/公告/排行/资料/确认框）
├── pages/ …（按 1.4 页面清单，含 ServerSelectPage / RegisterPage /
│   │                                 #   ModeSelectPage / ModeLobbyPage / ProfilePage）
├── theme/ …（不变）
├── controls/ …（不变）
└── js/
    ├── format.js                  # 纯展示工具（时间/昵称省略/牌名排版）
    └── i18n.js                    # ★新增：文案映射表（2.5）
```

**目录规范补充红线**：
- ④ `fx/` 内**禁止出现任何 `gameClient.xxx` 的规则类调用**（只允许读 `eventPushed` 传来的 evt 对象）；
- ⑤ `components/` 内**禁止直接订阅信号**（组件只接属性入参，由父级页面绑定），保证组件可复用与可单测；
- ⑥ `ask/` 内**禁止出现除 `answerAsk()` 之外的写操作**（且 `answerAsk()` 只能由宿主 `AskOverlay` 调用，面板只许发信号）；
- ⑦ 一个文件只放一个根组件，文件名 == 组件名（QML 规范要求）。
- ⑧ `qml/fx/` 内**禁止引用任何位图资源**（特效一律 `FontFx` 或自绘）；
- ⑨ `resources/images/` 下只允许 `heroes/**` 与 `cards/**` 两类，见 3.6。

**落地核对（2026-11-17 实测）**：`qml/fx/` 实际 **27 个文件**，与上表逐项一致（判据 V10-1a 用目录实扫 + `qrc` 登记双向比对，**双向**：目录里有而 qrc 未登记 = 运行时静默找不到、目录外多登记 = 构建失败）。三个「槽位」组件的存在理由是**去重**：`FxFloatSlot` 被伤害/回复/技能/拼点/判定 5 处共用，`FxCardSlot` 被展示牌/拼点/判定共用，`FxSeatFlash` 被使用/伤害/回复共用——若各自内联一份 `FontFx` + 定位逻辑，5 份实现会各自漂移。

#### 10.3.4 官方出牌指示线与出牌动画规范（F-77）

**对标依据**：游卡 OL / 十周年的出牌指示线是「**从使用者指向目标的带箭头线**」，群体牌/技能**同时指向所有目标**（官方缺陷单曾以「指示线应该指向所有角色」为标准提出修正）；确定/取消/结束按钮常驻且彼此拉开距离；出牌有专属字效与牌飞行。本工程全部以 `FontFx` + `Rectangle` + 静态 `Shape` 自绘实现，**零位图、零 Shader、性能优先**（3.7.4）。

**A. `TargetLineLayer` 统一参数**

| 项 | 规定 |
|---|---|
| 路径 | 起点 = 来源座位卡中心，终点 = 目标座位卡中心；二次贝塞尔，控制点向 `stage` 中心偏移 `0.12·centerW`，避免穿过武将立绘脸部。**静态路径只算一次**，动画只改 `opacity` |
| 草稿态（选牌/选目标中） | 朱砂 `cinnabar.light` 2dp **虚线**（dash 6/4），无箭头，随选择实时重画；目标集合只取 `queryLegalTargets()` 返回值（8.9） |
| 确认态（`EVT_CARD_USE`） | 外层 3dp 朱砂实线 + 内芯 1dp 古铜金 + 末端自绘三角箭头（边长 10dp）；180ms 由起点 `opacity` 生长到终点 |
| 多目标 | `CardUseEvt.targets[]` 每个目标各画一条分叉线，**同一批同时生长**；AOE 按 8.11.6 队列逐个点亮对应线（未轮到的线保持草稿态）。★**真实主路径限制（S-7）**：真机普通出牌走 `CARD_MOVE(HAND→PROCESSING, reason=use_card)`（`engine.cpp:2301`），该事件**不带 `targets[]`**；`EVT_CARD_USE`(4) 在真机仅流离等改指时产生（`engine.cpp:4022`）。因此「他人出牌的分叉线 / AOE 目标高亮」**无法在客户端独立全量还原**，必须由服务端在 `CARD_MOVE(reason=use_card)` 上补 `targets[]`（或让引擎对普通出牌也发 4 号码）。客户端已按协议实现：`targets[]` 存在时画全量分叉，缺失时退化为「主目标一条 + 逐次 `EVT_DAMAGE` 追加」，**不伪造目标**。C-03 只解决 `EVT_CARD_USE` 分支，未解决 `CARD_MOVE` 分支——这是服务端契约缺口，登记为 S-7 |
| 拿牌/拆牌 | 线从**原持有者 → 获得者**，箭头指向获得者（表示牌的流向），附「B 获得 A 的一张牌」中文（10.3.1）。★落点：出牌与求桃走 `TargetLineLayer`；**拿牌线由 `CardMoveFx` 自带**（它与文案、飘字同拍，再走 `lineRequested` 会画两条线）。两种实现都只改 `opacity`，路径静态 |
| 求桃线 | `EVT_DYING` 期间，当前被询问者 → 濒死座位，**纯金** 2dp + 桃形端点；每次换人重画（3.7.2） |
| 消散 | 命中/响应后 240ms，由箭头端向起点 `opacity→0`；`reduceMotion` 时直接显隐 |
| 层级 | z=20 与 `EventFxLayer` 同层，`enabled:false` 不吃鼠标；不占常驻布局（4.5.5 红线 2） |

**B. 出牌动画矩阵（逐牌类，全部 ≤600ms、全部属性动画）**

| 牌 / 场景 | 字效 | 飞行 / 光效（廉价等价） | 音频 id（10.5） |
|---|---|---|---|
| 【杀】 | 血红大「杀」斜切冲入 + 双层矩形呼吸 | 单环 `scale+opacity` + 目标座位矩形闪烁 + `−N` 飘字 | `sfx_card_sha` |
| 【闪】 | 银白「闪」斜掠 | 单个半透明银色覆盖罩 240ms | `sfx_card_shan` |
| 【桃】/【酒】 | 翠绿「桃」/ 琥珀「酒」上浮 | `+1` 绿飘字 + 血条逐格点亮 | `sfx_card_tao` / `sfx_card_jiu` |
| 【无懈可击】 | 金色「无懈」横排 | 单个金色覆盖层横贯 → 被抵消牌位降 `opacity` 后退 → 覆盖层整体淡出（**无粒子**） | `sfx_card_wuxie` |
| 锦囊（过拆/顺牵/决斗/AOE/桃园/五谷） | 牌名书法字 + 类型色描边 | 牌位由来源飞入 `stage` 停留 400ms → 分叉指示线 → 逐目标结算 | `sfx_card_trick` / 各专用 id |
| 装备 | 「装备」小字 + 装备名 | 牌飞入对应槽位 + 旧装备飞向弃牌堆 + 武器槽范围数字更新 | `sfx_card_equip` |
| 判定 | ✓ / ✗（U+2713 / U+2717） | 判定区牌翻牌 180° + 成败 `opacity` 反馈 + 改判角标 | `sfx_judge` |
| 技能发动 | 技能中文名金色浮现 | 来源→目标指示线 + `costs[]` 消耗牌展示；按 `kind` 分级（10.3.6） | `voice_<hero>_<skill>` |
| 濒死求桃 | 「X 号位濒死 · 求桃」 | 五步序列（10.3.1 / 3.7.2），每步 ≤400ms | `sfx_dying` + `sfx_card_tao` |
| 阵亡 | 「阵亡」暗色浮现 | `opacity→0.55` + 身份徽章翻转亮明 + 奖惩两步连播 | `voice_<hero>_death` |

**B 表落点（2026-11-17 实测）**：字效全部由 `qml/fx/CardUseFx.qml::_modeOf(code)` 选档 —— 【闪】`slide`、【桃】/【酒】`floatUp`、【无懈可击】`wave`、其余（杀/锦囊/装备）`impact`；配色由 `_schemeOf(code)` 取 `SgsTheme.fx.*`。判定/技能/阵亡/濒死各有独立组件（`JudgeFx` / `SkillFx` / `DeathFx` / `DyingTaoFx`），不复用出牌字效。

**C. 性能实现（覆盖 B 表全部字效与 8.2.4 阶段文字光效）**：一律按 3.7.4 的白名单执行——属性动画只改 `x/y/scale/opacity/rotation/color/border.color`；光效 = 2 层半透明矩形；冲击波 = 单个圆角矩形环；碎散 = 整块覆盖层淡出；**禁止** `Glow`/`DropShadow`/`Blur`/`ShaderEffect`/`Repeater` 粒子/`PathAnimation`/屏幕震动。所有语义色取 `SgsTheme.fx.*`（3.8.7）。

**D. 纪律**：① 动画只消费 `eventPushed(evt)` 与 `currentAsk`，**不读 `state_`、不调 `Query`**（10.3.2 红线）；② 音频由 `SgsAudio` 消费同一条 `evt → audioId` 映射，与动画同队列串行；③ 队列上限 32，超出丢最旧；④ `reduceMotion` 直接跳终态；⑤ 任何动画不得阻塞 Ask 面板交互；⑥ **零资源**：不引入任何位图、音频序列帧或第三方特效资源。

#### 10.3.5 中央处理区牌位生命周期（★官方对标）

**处理区牌位问题**：有人出【杀】→ 牌进入中央处理区 → 对方出【闪】→ 结算完成 → 这些牌从处理区进弃牌堆；牌在处理区展示时**是否有移动、变暗、再消失**？——有，下面把整条生命周期定死。

**服务端源码证据（决定事件序列）**

| 事实 | 源码 |
|---|---|
| 处理区是独立牌区 | `sgs/event.h:74` `enum class CardArea { DECK=0, DISCARD=1, PROCESSING=2, HAND=3, EQUIP=4, JUDGE=5 }`；`game_state.h:94` `GameData::processing_area` |
| 使用牌入处理区 | `engine.cpp:481-484` `processing_area.push_back(c)` + `MoveCards HAND→PROCESSING`；`engine.cpp:2643-2647` 打出/响应牌同样入区 |
| 结算收尾（一次性清空） | `engine.cpp:507-515` `flush_processing(reason)`：`fire_cards_move(-1, PROCESSING, DISCARD, count, reason)` 后逐张 `move_to_discard` |
| 时机 | `engine.cpp:4175-4186` `Timing::CardUseEnd` / `CardUseAfter` |
| 客户端 | `game_client.cpp:227-240` `decode_event` case 3 已解出 `from_area/to_area/cards[]`；`eventPushed(em)` 当前只透出 `seq/evt/seat/target/value/card/skill/reason`（1608-1617） |

★**按源码对拍**：处理区状态机**不要求新增属性、不改协议**，UI 用 QML 本地 `StageModel` 由现有 `eventPushed` 字段序列 + `reason` 推导；若后续要 100% 精确，见本节末尾的可选增强（对应 2.7 C-03）。

**UI 本地状态机（零 C++ 改动）**

| 态 | 触发（现有字段） | 表现（全部属性动画） |
|---|---|---|
| `IDLE` | — | `stage` 无牌位，仅牌堆位 / 弃牌位（8.1.1） |
| `ENTER` 入区 | ① `evt=4 CARD_USE`（`card`=牌 raw、`seat`=来源、`target`=主目标）；② **真机主路径** `evt=3 CARD_MOVE` 且 `fromArea=HAND(3) → toArea=PROCESSING(2)` 且 `reason="use_card"`（`engine.cpp:2301`）。★两者是**同一语义的两条通道**：服务端从不发 4，只发 ②；Mock 发 4 用于覆盖分支。判据 `C10-18m` 锁死两条都在 | 牌位从来源座位 / 手牌区**平移飞入** `stage` 中央（两段线性 `x/y`，280ms）→ 落下后 200ms `fx.gold` 金边常亮；同批多张按序错位 60ms |
| `ACTIVE` 结算中 | 目标响应 Ask 期间 | 牌位保持 + `opacity 0.92↔1.0` 呼吸（240ms，2 层矩形）；目标座位 `TargetHighlight` 高亮、指示线草稿态 |
| `RESPONSE` 响应牌并入 | `evt=19 ASK_ANSWERED`（C-01 已补齐），或 `evt=3` 且 `fromArea=HAND(3) → toArea=PROCESSING(2)`（C-03/C-16 已把 `fromArea`/`toArea` 透出到 `em`）。★判定优先用**牌区**，`reason` 白名单只作老服务端回退：引擎 `fire_cards_move` 的 reason 随调用点变化 `draw/give/equip_replace…`，拿 reason 当唯一判据会让 `RESPONSE` 态永远进不去 | 响应牌（闪 / 杀 / 无懈 / 桃）飞入 `stage` **并排**展示（不与使用牌重叠），原牌保持 |
| `RESOLVED` 变暗 | `evt=3 CARD_MOVE` 且 `reason` 为收尾类（`discard` / `delayed_resolved` / `judge_replace` 等），或 `flush_processing` 对应的批量 `count>1` | **全部处理区牌位同时**：`color → fx.dim` + `opacity 1→0.45` + 下沉 `8dp`，240ms；角标「结算完成」 |
| `DISCARD` 淡出 | 同一批次下一帧 / 240ms 后 | 牌位整体向**弃牌堆位**（`stage` 右上角 48×64 牌背）平移 + `opacity→0` + `scale 1→0.9`，240ms；清空 `StageModel` |
| 强制清空兜底 | `evt=1 TURN_CHANGE` 或下一个 `evt=4` 到来时仍有牌位 | 直接清模型（不播动画），避免残留；`reduceMotion` 时 `ENTER/RESOLVED/DISCARD` 全部跳终态 |

**布局**：`stage` 内最多并排 `min(牌位数, 4)` 个牌位，每位 `cardW = clamp(round(0.22·stageW), 62, 92)`、`cardH = cardW / r_c`；水平居中、间距 `8dp`；超出 4 张折叠为「+N」角标（全量仍可从战报查）。牌位用 `CardFrame` 自绘（无图时牌名居中靠上 + 花色点数，3.5），**不引入任何位图**。

**牌面数据来源（2026-11-17 三次审查定死，优先级从高到低）**

| 优先级 | 来源 | 覆盖范围 | 说明 |
|---|---|---|---|
| ① | `em.cardNameCn` / `cardCode` / `cardSuit` / `cardRank` / `cardType` | **所有** code 3/4/10/16 事件（含别人出的牌） | 由 `game_client.cpp::applyEvent()` 从静态牌库（`sgs::card_spec`）补齐，零协议改动。★花色/点数**只有这一条通道**能拿到——页面手里没有牌库 |
| ② | 页面 `resolveStageCard(rawId)` | 仅**本人手牌**里还在的牌 | 牌一旦 HAND→PROCESSING 就已移出手牌模型，实测查不到；保留它只为「自己手里的牌」多一层兜底 |
| ③ | 「?」牌背 | 以上都没有 | 属于「服务端没给牌 id」的兜底，不是设计目标 |

★红线：**不得**把 ② 当主通道——原实现正是如此，导致 8 人局里除自己出牌外处理区恒显「?」（判据 `C10-18r` 锁 ① 的三个花色键，`C10-18s` 锁 Mock 镜像同键名）。Mock 侧若继续填自造 id（`200+seq`），L2 会全绿但一张牌面都证明不了。

**红线**：① `StageModel` 是**纯 QML 本地展示态**，不写 `state_`、不上传、不入录像、不影响 `state_fp`；② 牌位内容只取 `eventPushed` 的 `card/cardNameCn/cardCode/cardSuit/cardRank/cardType/reason/seat/target` 与 `cardDesc()` 查表（后者只作本人手牌兜底），**不做任何规则判断**；③ 不得因推导不出精确 `from_area/to_area` 而编造牌堆总数（8.11.9）；④ **可选增强（按 2.4 纪律登记）**：若后续要求 100% 精确，可在 `applyEvent()` 组装 `em` 时顺手多塞 `from/to/cards`（C++ 里 `decode_event` 已解好，零协议改动、零新增属性），登记为 S10.x 展示层增强。

#### 10.3.6 后续扩展武将包的界面预留

| 能力 | 当前标准包 | 服务端数据 | UI 组件 / 界面 | 生效条件 |
|---|---|---|---|---|
| **拼点** | **无产生点**（`skill_db.cpp:159` 只有 `pindian` 条件位；`sgs_core` 无拼点实现） | 协议 `EVT_PINDIAN=11` 的 `PindianEvt{seat_a,seat_b,card_a,card_b,winner_seat,reason}` **已定义并编码**（`session.cpp:203-212`）；`ASK_PLAY_CARD_PINDIAN`(15) 已有 AskType | **`AskCardPanel`**（选一张手牌）+ **`PindianFx.qml`**（双方牌并排 → 比大小 → 赢家金框 +「X 号位拼点获胜」）；`9.2` 已登记 type 15 面板 | 服务端补拼点产生点即生效，**UI 零改动**（S-3 / V10-11） |
| **过河拆桥选牌** | **已实现** | `trick.cpp:163-185` 二次 `ASK_CHOOSE_CARD`，`option_cards` = 目标**手牌 + 判定区 + 装备区**，`actor` = 牌的归属者（G-02 已下发） | **`AskCardPanel`**：目标手牌显**牌背 + 序号**（隐藏信息，不泄露具体牌）、判定区/装备区显**明牌牌名 + 花色点数**；面板标题「选择 X 号位的一张牌拆置」；`chosen_cards` 回传 | 已可验收（V9-2 / V10-7 / V10-25） |
| **摸牌动画** | 已实现 | `EVT_CARD_MOVE`(3) `DECK→HAND`，`cards[]` 仅 owner 可见 | `CardFlyAnim`：牌背 `Rectangle` 逐张从牌堆位飞入手牌区（200ms）+ 新牌 200ms 金边；他人只 `handCount+1` 飘字 | 10.3.1 |
| **技能发动（锁定 / 触发 / 主动 / 主公）** | **已实现** | `engine.cpp:3111-3122` `EVT_SKILL_FIRE`(12)（只在初次发动发，消耗事件在前、效果事件在后）；`SkillFireEvt{src_seat,skill_id,targets,costs}`；`heroSkills()` 提供 `locked/lord/desc` | **`SkillFx.qml`**：技能中文名书法字浮现 + 来源→目标指示线 + `costs[]` 消耗牌；**按 `kind` 分级**：锁定技 = 银白 +「锁定」角标；主公技 = 金 +「主公」角标；主动/触发 = 金 + 类型角标 | 已可验收（V8-40） |
| **觉醒技 / 限定技「大招」** | 标准包无（属扩展包） | 走**同一条** `EVT_SKILL_FIRE`，无专属事件码；`HeroSkillDef` 扩展 `kind` 即可 | 预留分级：觉醒 = 全屏金横幅「觉醒」+ 武将框金光 + 血条上限变化；限定 = 朱砂全屏横幅 +「限定」角标 + 技能 chip 置灰「已发动」；**不新增事件码、不改协议** | 扩展包落地时按 `kind` 自动生效，UI 零结构改动 |
| 判定 / 改判 | 已实现 | `EVT_JUDGE`(10) + `ASK_JUDGE_REPLACE`(16) | `JudgeFx.qml` + `AskCardPanel` | 10.3.1 |
| 五谷丰登 / 展示牌 | 已实现 | `EVT_CARD_SHOWN`(18) + `ASK_CHOOSE_CARD` | `CardShownFx.qml` 阵列浮层 | 10.3.1 |
| 牌堆剩余张数 | 服务端无数据 | 无字段 | 信息条预留绑定位（当前显 `—`） | S-4（8.11.9） |

服务端插件已实现的每条逻辑都有对应 UI——拼点、觉醒/限定技是**服务端尚未实现**的扩展点，UI 已按「事件码 + Ask 类型」预留组件，服务端补上即生效；过河拆桥、摸牌、技能发动、判定、五谷全部有界面且已可验收。

### 10.4 提示与告警（F-43）

- `errorOccurred(code,msg)` → Toast（业务错误码中文文案见附录 C）。
- `askConsistencyWarning(detail)` / `snapshotFpMismatched(localFp, remoteFp)` → **软告警**：仅日志 + 调试模式提示，**不阻断对局**（12.6 B2）。

**落地口径（2026-11-17 实测）**

| 项 | 规定 |
|---|---|
| 唯一落点 | `qml/main.qml::softWarn(kind, detail)`；两条信号在 `Connections { target: gameClient }` 内转为 `win.softWarn("ask", detail)` / `win.softWarn("fp", "本地 X / 远端 Y")`。**不在页面、不在 fx 层、不另建 Toast 处理器** |
| 日志 | 无条件 `console.log("softwarn.<kind>=<detail>")`——这是 L2 唯一可断言的证据（`softwarn.ask` / `softwarn.fp`） |
| 提示 | **仅** `sgsDebug === true`（`--debug` / `SGS_DEBUG=1`）才追加一行 `AppUi.toast(...)`；正常玩家不被打扰 |
| 不阻断语义 | 不弹模态、不清状态、不停对局、不改 `currentAsk`、不发协议；软告警期间对局继续可操作（V10-R6a/b/c） |
| 注入开关 | `SGS_MOCK_SOFTWARN=1` 时 Mock **延后 1500ms** 发这两条信号。★为什么延后：原来在 QML 建树前 `emit`，信号整条丢失、取证"接了但零证据"——注入类开关必须保证接收方已存在 |

### 10.5 配音插入点总表（★全部插入点，逐项可实现）

> 本节是**配音插入点的唯一清单**；音频目录、命名、兜底、音量与并发规则统一在 **3.9**，本节不重复定义。所有条目只由 `eventPushed` / 页面状态 / `currentAsk` 触发，走同一个 `SgsAudio.play(id, group)` 入口。音频资源由用户提供，**未提供即走 3.9.4 的程序合成默认音**，不影响任何一条流程。

**四张表的代码落点（2026-11-17 实测，`qml/js/audio_map.js`，`.pragma library` 纯函数）**

| 表 | 入口函数 | 覆盖 | 调用方 |
|---|---|---|---|
| A（A1–A9） | `bgmForRoute(page, ctx)` | 场景 BGM，路由驱动、单路循环；`LoginPage`/`RegisterPage` 复用 `bgm_connect`、`ModeLobbyPage` 复用 `bgm_hall`（不重启不交叉淡入）；`ReplayPage` 返回空 = 默认静音 | 页面路由变化时由 `SgsAudio` 调用 |
| B（B1–B10） | `uiSfx(kind)` | UI 操作音效；未知 `kind` 返回空串（静默，不报错） | 控件点击 / Tab / 发送 / 准备 / 建房 / 确定取消 / 告警 / 托管 / 设置 |
| C（C1–C20） | `forEvent(em, ctx)` | 对局流程与事件；`ctx.cardCode(em)` 由调用方注入牌 code → `sfx_card_<code>`，未知 code 回落 `sfx_card_generic`（纪律第 4 条） | `EventFxLayer._audioFor()`，与动画**同一队列同一拍** |
| C（C21–C26） | `uiSfx(kind)` | 属页面/输入态（倒计时 5s、超时、结算、逃跑、软告警、托管），**不挂在事件队列上**（它们不对应 `evt`） | 页面状态绑定 |
| D（D1–D4） | `voiceForEvent(em, ctx)`；id 模板由 `voiceId(kind, heroId, skillId)` 生成 | `evt=9`→`death`、`evt=12`→`skill`、`evt=21`→`enter`；`ctx.heroOf(seat)` 注入座位→`heroId` 查表。缺 `heroId`/`skillId` 时返回空 → **只走字幕 + 短提示音**，不吞事件 | `EventFxLayer` 与动画同队列 |
| 结算正负 | `selfWon(result, mySeat)` + `_sideOfRole()` | 判定己方胜负（主忠/反贼/内奸 → 座位侧推导），供 A7/A8、C23、D3 | 结算页 |

> ★**表与代码必须一一对应**：任何新增音频 id 先加到本表，再加到 `audio_map.js` 对应入口；判据 V10-11a…o 按本表逐行核对（A9 / B10 / C26 / D4 各一，且不得有表外 id）。

**A. 场景音乐（BGM，单路循环）**

| # | 触发点 | 时机 | 音频 id | 通道 | 优先级 | 可打断 | 兜底 |
|---|---|---|---|---|---|---|---|
| A1 | 启动 / 服务器选择页 | `ServerSelectPage` 进入 | `bgm_connect` | BGM | 低 | 是 | 静默 |
| A2 | 首页 / 模式大厅 | 登录成功进 `ModeSelectPage` | `bgm_hall` | BGM | 低 | 是 | 静默 |
| A3 | 房间 | 进 `RoomPage` | `bgm_room` | BGM | 低 | 是 | 静默 |
| A4 | 身份局对局开始 | `inGame=true` 且 `mode_id` 为身份局 | `bgm_game_identity` | BGM | 低 | 是 | 静默 |
| A5 | PVE 对局开始 | `pveSessionStarted()` | `bgm_game_pve` | BGM | 低 | 是 | 静默 |
| A6 | 武将专属 BGM（预留） | 特定武将登场 / 专属状态 | `bgm_hero_<heroId>` | BGM | 中 | 是 | 回落 A4/A5 |
| A7 | 结算胜利 | `gameOver` 且己方胜 | `bgm_victory` | BGM | 中 | 是 | 静默 |
| A8 | 结算失败 | `gameOver` 且己方负 | `bgm_defeat` | BGM | 中 | 是 | 静默 |
| A9 | 回放页 | `ReplayPage` 进入 | —（**默认静音**） | — | — | — | — |

> ★`LoginPage` / `RegisterPage` 沿用 A1 的 `bgm_connect`（同一场景不重启），`ModeLobbyPage` 沿用 A2 的 `bgm_hall`（不重启、不交叉淡入）；页面切换不产生额外 BGM 触发点。

**B. UI 操作音效（SFX）**

| # | 触发点 | 音频 id | 通道 | 兜底 |
|---|---|---|---|---|
| B1 | 任意按钮点击 | `sfx_ui_click` | SFX | 合成 660 Hz 60ms |
| B2 | Tab 切换（房间 / 世界、设置分组、回放控制） | `sfx_ui_tab` | SFX | 同上 |
| B3 | 发送聊天消息成功 | `sfx_ui_send` | SFX | 同上 |
| B4 | 准备 / 取消准备、房主改配置 | `sfx_ui_ready` / `sfx_ui_confirm` | SFX | 同上 |
| B5 | 建房 / 加入房间 / 快速加入成功 | `sfx_ui_enter_room` | SFX | 同上 |
| B6 | 确定 / 取消 / 结束出牌按钮 | `sfx_ui_confirm` / `sfx_ui_cancel` / `sfx_ui_end` | SFX | 同上 |
| B7 | 返回（逃跑）二次确认弹出 | `sfx_ui_warning` | SFX | 880 Hz 间歇 |
| B8 | 托管开启 / 关闭 | `sfx_flow_trustee` | SFX | 同上 |
| B9 | 主题 / 音量设置变更 | `sfx_ui_click` | SFX | 同上 |
| B10 | Toast / 系统告警 | `sfx_ui_warning` | SFX | 同上 |

**C. 对局流程与事件（SFX / VOICE）**

| # | 触发点 | 事件 / 状态 | 音频 id | 通道 | 优先级 | 可打断 | 兜底 |
|---|---|---|---|---|---|---|---|
| C1 | 开局身份揭示 | `GameStartPush` / `inGame=true` | `sfx_flow_start` | SFX | 中 | 是 | 合成 |
| C2 | 选将：候选卡 hover / 确认 | `ASK_HERO_PICK` | `sfx_ui_click` + D4 登场语音 | SFX/VOICE | 中 | 是 | 合成 + 字幕 |
| C3 | 回合开始 | `EVT_TURN_CHANGE`(1) | `sfx_flow_turn` | SFX | 中 | 是 | 合成 |
| C4 | 六阶段推进 | `EVT_PHASE_CHANGE`(2) | `sfx_flow_phase` | SFX | 低 | 是 | 合成（每阶段一次，不重复） |
| C5 | 摸牌 | `EVT_CARD_MOVE`(3) `from=DECK to=HAND` | `sfx_flow_draw` | SFX | 低 | 是 | 合成 |
| C6 | 弃牌 | `EVT_CARD_MOVE` `to=DISCARD` + `ASK_DISCARD` | `sfx_flow_discard` | SFX | 低 | 是 | 合成 |
| C7 | **出牌（按牌名）** | `EVT_CARD_USE`(4) | `sfx_card_<code>`（`sha` / `shan` / `tao` / `jiu` / `wuzhong...`） | SFX | **高** | 否 | 未知 code → `sfx_card_generic` |
| C8 | 响应（杀 / 闪 / 桃 / 无懈） | `EVT_ASK_ANSWERED`(19) | `sfx_card_<code>` | SFX | 高 | 否 | 同上 |
| C9 | 顺手牵羊 / 过河拆桥（拿牌 / 拆牌） | `EVT_CARD_MOVE` `reason=steal/gain` | `sfx_flow_steal` | SFX | 中 | 是 | 合成 |
| C10 | 装备 / 换装 | `EVT_EQUIP_CHANGE`(16) | `sfx_flow_equip` | SFX | 中 | 是 | 合成 |
| C11 | 判定翻牌 / 判定成功 / 判定失败 | `EVT_JUDGE`(10) + `success` | `sfx_flow_judge` / `sfx_flow_judge_hit` / `sfx_flow_judge_miss` | SFX | 中 | 是 | 330 / 880 Hz 合成 |
| C12 | 拼点（预留） | `EVT_PINDIAN`(11) | `sfx_flow_pindian` | SFX | 中 | 是 | 合成 |
| C13 | 伤害 | `EVT_DAMAGE`(5) | `sfx_flow_damage` | SFX | 高 | 否 | 220 Hz 噪声合成 |
| C14 | 回复 | `EVT_RECOVER`(7) | `sfx_flow_recover` | SFX | 中 | 是 | 合成 |
| C15 | 濒死 / 求桃 | `EVT_DYING`(8) + `RESPOND_TAO_*` | `sfx_flow_dying` | SFX | **高** | 否 | 合成 |
| C16 | 阵亡 | `EVT_DEATH`(9) | `sfx_flow_death` + **D2 阵亡语音** | SFX/VOICE | **最高** | 否 | 合成 + 字幕 |
| C17 | **技能发动** | `EVT_SKILL_FIRE`(12) | **D1 技能语音** + `sfx_flow_skill` | VOICE/SFX | 高 | 是 | 字幕 + 合成 |
| C18 | 五谷丰登 / 展示牌 | `EVT_CARD_SHOWN`(18) | `sfx_flow_shown` | SFX | 低 | 是 | 合成 |
| C19 | 横置 / 翻面 | `EVT_CHAINS`(13) / `EVT_FLIP`(14) | `sfx_flow_chain` / `sfx_flow_flip` | SFX | 低 | 是 | 合成 |
| C20 | AOE 群体结算（逐目标推进） | `CardUseEvt.targets[]` + 连续 `EVT_ASK_ANSWERED` | `sfx_flow_aoe` | SFX | 中 | 是 | 合成（每目标一次，不叠加） |
| C21 | Ask 倒计时剩余 5 秒 | `currentAsk.timeout_ms` 单调钟 | `sfx_flow_warning` | SFX | 中 | 是 | 880 Hz 间歇 |
| C22 | Ask 超时 | `askTimedOut` / `EVT_ASK_ANSWERED` | `sfx_flow_timeout` | SFX | 中 | 是 | 合成 |
| C23 | 胜负结算 | `gameOver(result)` | `bgm_victory` / `bgm_defeat` + **D3 胜利语音** | BGM/VOICE | 高 | 是 | 静默 + 字幕 |
| C24 | 逃跑 / 阵亡离场 | `fled=true` / 存活期 `LeaveRoom` | `sfx_flow_flee` | SFX | 中 | 是 | 合成 |
| C25 | 断线 / 重连 / 一致性软告警 | `snapshotFpMismatched` 等 | `sfx_ui_warning` | SFX | 中 | 是 | 合成 |
| C26 | 托管态变化 | `trusteeChanged` | `sfx_flow_trustee` | SFX | 低 | 是 | 合成 |

**D. 武将台词（VOICE，官方四类）**

| # | 类别 | 触发时机 | 音频 id 模板 | 多条随机 | 兜底 |
|---|---|---|---|---|---|
| D1 | **技能台词** | `EVT_SKILL_FIRE` 且 `skill_id` 可映射 | `skill_<heroId>__<skillId>_<nn>` | 同 clip 多条随机取一 | 中文技能名文字字幕 + 短提示音 |
| D2 | **阵亡台词** | `EVT_DEATH`，取阵亡者 `heroId` | `voice_<heroId>__death_<nn>` | 同上 | 「X 号位阵亡」字幕 + 短提示音 |
| D3 | **胜利 / 最佳（MVP）台词** | `gameOver` 己方胜，取本人 `heroId` | `voice_<heroId>__win_<nn>` | 同上 | 字幕 + 短提示音 |
| D4 | **登场 / 选将台词** | 选将确认、开局亮将 | `voice_<heroId>__enter_<nn>` | 同上 | 字幕 + 短提示音 |

> ★台词**文本**不属于协议：由 `resources/audio/subtitles.json`（可选）或 `i18n.js` 的技能名 / 牌名 / 阵亡文案提供字幕；两者都缺时**不显示字幕**，但仍播放短提示音，界面与对局不受影响。

**插入纪律**

1. 音频只由 10.5 表登记的触发点产生；与 `EventFxLayer` **共用同一条按 `seq` 串行的事件队列**，同一次事件不播两遍（10.3.2 第 6 条）。
2. 音频**不参与任何规则判断**：不读 `state_`、不调 `Query`、不改 `currentAsk`、不影响 `state_fp`、不进录像。
3. `reduceMotion` 只影响动效，不影响音频；`muteAll` / 无音频设备时仍走 id 解析与字幕，不播放波形，零报错。
4. 未知 `code` / `skill_id` / `heroId` 一律回落 `*_generic`，**不报错、不静默吞掉整个事件**。
5. VOICE 单通道，阵亡 > 技能 > 胜利 > 登场；SFX ≤ 3 路；BGM 单路循环（3.9.5）。
6. 音频加载与播放**永不阻塞**事件队列与 Ask 应答；播放失败只记 DEBUG 日志，不弹 Toast。

### 10.6 验收步骤

| 编号 | 验收项 | 方法 | 通过判据 | 自动/人工 |
|---|---|---|---|---|
| V10-1 | 事件映射完整 | 见本节 | 一整局中对 21 类事件逐项核对表现（可借 `--json-log` 与事件计数交叉验证），登记触达清单 | 自动+人工 |
| V10-2 | 未知事件码 | 见本节 | Mock 推 `evt=99`，界面忽略且不报错、不崩溃 | 自动+人工 |
| V10-3 | 战报 | 见本节 | 按方案 B 由 `EventFxLayer` 本地生成中文战报，逐条入列、顺序正确，超 500 行滚动丢弃旧行；`GameLogPush` 补发后入口不变 | 自动+人工 |
| V10-4 | 软告警不阻断 | 见本节 | 注入一次 `askConsistencyWarning`，对局继续可操作 | 自动+人工 |
| V10-5 | 动效不阻塞输入 | 见本节 | 动效播放期间玩家仍可点击操作（动效层 `enabled:false`，不吃鼠标事件） | 自动+人工 |
| V10-6 | 摸牌可见（本人） | 借 `debug_tools` 固定武将打一局，记录每次摸牌 | 本人手牌区逐张新增且带 200ms 新牌高亮；他人只 `handCount` +1，不显示具体牌 | 自动+人工 |
| V10-7 | 弃牌流程 | 触发【过河拆桥】/弃牌阶段 | `DiscardPanel` 按 `min_choose` 约束启用/禁用确认键；弃牌后手牌减少、中央区演「本次弃 N 张」（不写总量） | 自动+人工 |
| V10-8 | 出牌表演 | 使用【杀】【顺手牵羊】各一次 | 中央区"来源 → 目标"方向连线与牌名表演完整；`view_as_skill` 非空时显示"视为 X"角标 | 自动+人工 |
| V10-9 | 顺手牵羊可辨识 | 构造一次【顺手牵羊】 | 界面明确显示"**A 获得 B 的一张牌**"的方向与文本，玩家无需看日志即可理解（★仅凭计数变化视为不通过） | 自动+人工 |
| V10-10 | 判定表演 | 被【乐不思蜀】命中 | 判定区翻牌 → 判定结果 ✓/✗ → 判定区牌移除；【鬼才】改判时提示改判者 | 自动+人工 |
| V10-11 | 拼点预留 | Mock 推 `EVT_PINDIAN` | 预留组件正确渲染双方牌与胜负；真实对局中不出现（服务端未实现，不判 FAIL） | 自动+人工 |
| V10-12 | fx 层不越权（红线） | 静态检查 `qml/fx/` 目录 | 检索 `gameClient.` 的规则类调用（`queryLegal`/`isCardPlayable`/`state`），命中 0；只允许读 `eventPushed` 的 evt | 自动+人工 |
| V10-13 | 战报（10.2） | 打一局 | 按方案 B 在右侧聊天区上半框逐条产生中文战报；若切方案 A 则消费 `GameLogPush` 且入口不变 | 自动+人工 |
| V10-14 | 配音插入点覆盖 | 按 10.5 表逐项触发 A1–A9 / B1–B10 / C1–C26 / D1–D4 | 每个插入点均解析出音频 id 并有可感知的反馈或字幕；无遗漏、无重复播放 | 自动+人工 |
| V10-15 | 音频不越权（红线） | 静态检查 `SgsAudio.play()` 调用点 | 只允许三类：① `EventFxLayer`（C 表事件音效 + D 表语音）② 页面路由（A 表 BGM）③ UI 控件基类 `GiltButton` / `GiltIconButton` / `SgsTabBar` / `ToastLayer`（B 表点击音）。检索 `state_` / `queryLegal` / 协议写入，命中 0 | 自动 |
| V10-16 | 并发与打断 | 8 人局连续 AOE + 技能 + 阵亡事件 | VOICE 始终单通道且按优先级打断；SFX ≤ 3 路；BGM 不被重复重启；事件队列不阻塞 | 自动+人工 |
| V10-17 | 静音 / 无音频设备 | 开启 `muteAll`、拔除音频设备、清空 `audio/` | 对局可完整进行，零报错、零弹框、零布局变化；字幕仍按 3.9.4 显示 | 自动+人工 |
| V10-18 | **指示线对标** | 【杀】单目标 /【南蛮入侵】8 人 /【顺手牵羊】/【濒死求桃】 | 草稿虚线→实线箭头；多目标分叉指向 `targets[]` 全体；拿牌方向反向；求桃线纯金指向濒死座位；240ms 消散；不吃鼠标 | 自动+人工 |
| V10-19 | **逐牌类动画完整** | 按 10.3.4 B 表逐项触发 | 10 类牌/场景均有专属字效与飞行光效，全部零位图；单帧并发 ≤3 组；`reduceMotion` 只留文字 | 自动+人工 |
| V10-20 | **濒死求桃序列** | 成功求桃 / 全员放弃各一次 | 五步完整、不显示顺序队列、不阻塞他人操作；成功后血条回格，失败后接 `DeathFx` | 自动+人工 |
| V10-21 | **开局揭晓** | 普通场 + PVE 各一局 | 选将（身份占位）→ `GameStartPush` → `GamePage` 身份翻牌 + 主公亮明 + 胜利条件 + 武将逐个翻亮 + 起始手牌飞入，时序与 2.2 源码表一致，无页面跳转空白帧 | 自动+人工 |
| V10-22 | **8 人局动画帧率** | 8 人满员 + AOE + 技能 + 阵亡 + 20 张手牌 + Ask 弹出，桌面基准机逐帧统计 | ≥55fps；并发 ≤3 组；禁用清单命中 0（3.7.4） | 自动 |
| V10-23 | **处理区生命周期** | 按 10.3.5 表逐态触发 | 五态齐全、序列与 `flush_processing` 一致；`StageModel` 不写 `state_`、不入录像、fp 零漂移 | 自动+人工 |
| V10-24 | **拼点预留** | Mock 推 `EVT_PINDIAN` + `ASK_PLAY_CARD_PINDIAN` | `AskCardPanel` 选牌 + `PindianFx` 双方牌并排、比大小、赢家高亮；真实对局不出现（服务端未实现，不判 FAIL） | 自动+人工 |
| V10-25 | **过河拆桥选牌** | 构造一次【过河拆桥】，目标有手牌+装备+判定区牌 | 手牌显牌背+序号（不泄露具体牌）、装备/判定区显明牌牌名+花色点数；面板标题带归属者座位；回传 `chosen_cards` 与服务端选中一致 | 自动+人工 |

**判据分层与执行口径（2026-11-17 落地）**

上表 25 条是**验收项**（对玩家可感知的功能编号），**不是脚本编号**。落地到可执行判据分三层，缺一层都不算过关：

| 层 | 载体 | 判据编号 | 覆盖什么 | 何时跑 |
|---|---|---|---|---|
| **L1 静态** | `examples/sanguosha_client/tests/check_s10_ch10.py`（108 项） | `C10-1a…C10-19f` | 文件落位/qrc 双向比对、21 码注册表与分派签名、五条解耦红线、`reduceMotion` 覆盖、飘字与五态、战报唯一出处、音频四表、软告警、布局契约、诊断开关、C++ 补键、入场飞行/DISCARD 平移/身份翻转/回放自动播放 | 秒级，任意机器，**每次改动必跑** |
| **L2 运行期** | `examples/sanguosha_client/tests/check_s10_ch10_runtime.py`（19 项） | `C10-R1a…C10-R7b` | 真的起 `sgs_qt.exe`：21 码**逐个**进分派（`fx.play evt=N ok=1`）、`fx.registry.count=21`、战报**真生成中文行**、未登记码忽略、逐码截图零告警、软告警不阻断 | 需 Windows 桌面会话 |
| **手动** | 判据文档第 4 章 | `M10-1…M10-12` | 观感/节奏/声音是否真响/真机事件触达/并发/帧率/录像回放 | 收尾时人工登记 PASS |

> ★**`V10-` 与 `C10-` 是两套编号**：`V10-x` 指本表验收项，`C10-x` 指脚本判据组。脚本输出里只会看到 `C10-`。
> ★**不许"脚本全绿"就宣判过关**：25 条验收项中 V10-6 / V10-16 / V10-21 / V10-22 / V10-25 的结论**只可能来自手动项**（自动化最多证明接线正确）。

**本章诊断开关登记（只读，不改任何业务行为）**

| 开关 | 作用 | 归属 | 纪律 |
|---|---|---|---|
| `--page pages/XxxPage.qml` | 直接进指定页（截图/取证前置） | 客户端 | 取证必须配 `route.page` 校验，防止"以为进了对局页其实是首页" |
| `--dump-shot <png>` / `--shot-delay <ms>` / `--shot-crop` / `--shot-size` | 截图与局部放大 | 客户端 | ★`--shot-size` 会额外等 400ms，算延时余量时要算进去；★截图必须用 `--dump-shot`（`--shot` 不是有效开关） |
| `--shot-hold-fx` | 全部动效时长 **×8 慢放**（`SgsTheme.holdScale`） | 客户端 | 只改时长，**不改几何与终态**；用于 400/600ms 级动效取证。★引用 `SgsTheme.dur()` 的动效才会被慢放 —— 短特效若写死字面时长（如早先 `ChainsFx` 的 520ms），取证会必然错过窗口 |
| `--debug` / `SGS_DEBUG=1` | 打开逐事件打点 `fx.play evt=.. seq=.. ok=..`、`fx.battleLog=`、`fx.damage.float`、`fx.death.tag`、`fx.chains.float`、`audio.play id=.. tier=..`、`softwarn.<kind>=`、`theme.holdScale=` | 客户端 | 非调试模式零输出 |
| `SGS_MOCK_EVENT_MS` | Mock 推事件节拍（`qBound(50, v, 60000)`） | Mock 构建 | 只存在于 Mock，Release 无此分支 |
| `SGS_MOCK_EVT` | 钉住单一事件码（未知码如 `99` 用于"忽略且不报错"） | Mock 构建 | 同上 |
| `SGS_MOCK_SOFTWARN` | 延迟 1500ms 注入 `askConsistencyWarning` + `snapshotFpMismatched` | Mock 构建 | ★必须延后发：建树前 `emit` 会整条丢失，取证变"接了但零证据" |
| `--replay <file> --replay-autoplay` | 打开录像并 2× 自动播放（配合 `--page pages/ReplayPage.qml` + `--dump-shot`） | **Release 构建** | Mock 构建不支持回放（页面提示"Mock 构建不支持录像回放"）；自动播放只读，不改录像内容 |

> 完整测试口径、复跑命令、手动项清单、缺陷表见 **`examples/sanguosha_client/docs/S10_ch10_测试与验收.md`**（本章唯一过关口径文件）。

---

## 11. 结算与通用页面（F-44、F-45、F-50、F-51）

### 11.1 结算面板（F-44）

- 数据：`gameOver(result)` → `winner_side`（0=主忠 / 1=反贼 / 2=内奸 / 3=平局）+ `results[]`（`seat/role/score_delta/fled`）。
- 展示：胜利阵营标题 + 逐座位（身份中文名 + 是否逃跑 + 积分增减）+ 自己那一行高亮。
- ★积分一律从 `results` 中自己那一行取（协议保留的 `score_delta_myself` 为兼容字段，不作为 UI 数据源，`sgs_game.proto` 已注明）。

### 11.2 返回与再来一局（F-45）

- **普通场 / 竞技场**：回 PREPARING → 直接 `setReady(true)`（框架 `endGame` 已自动重置就绪态）→ 等房主 `startGame()`；UI 显示"已准备，等待房主开局"。
- **PVE**：无房间可回 → 点"再来一局"重新 `createPveSession()`（同配置，旧会话未回收时先离会再重建）；点"返回大厅"回大厅「人机对战」页签（保留 `selectedModeId`，★#191）；UI **不显示**"返回房间"（PVE 无框架房间）。
- 两条分支**不可复用**（7.3.2 PVE 不回 PREPARING）。

### 11.3 设置页（F-50）

> ★**2026-11-13 按行业标准重做（用户评审）**：旧版是「一列分组卡纵向滚动」，不像专业游戏设置界面。现改为**左侧一列 tab + 右侧内容区**，选中项唯一真源 `AppUi.settingsTab`。分栏：**音频 / 画面 / 录像 / 连接 / 账号安全**（4.5.3 D）。

- **音频 tab（3.9.5）**：`volumeBgm` / `volumeSfx` / `volumeVoice` 三组滑块 + `muteAll` 开关。★三组音量由**首页音量按钮移入本 tab**（用户定稿：音量不单独放置）；「语音字幕」开关（控制 `subtitles.json` 是否显示）；未提供 BGM 时显示「未提供背景音乐」提示。
- **画面 tab（主题选择，3.8.7）**：下拉列出 `resources/theme/*.json` 与 `SGS_ART_DIR/theme/*.json`，**选择后即时生效**，不重启、不重建对局；旁边显示当前配色预览卡（取 3.8.6 的 `bg.base / gold / card.paper` 三色）；含 `reduceMotion` 开关、视口与缩放因子说明。
- **录像 tab**：录像开关（`recordEnabled` + `recordDir()` 目录）+ 「打开录像列表」（走 4.5.7「先选文件」链路）。
- **连接 tab**：服务器列表入口（跳 `ServerSelectPage` 的「添加 / 编辑 / 删除 / 重新读取配置」，与 4.5.1 共用同一个 `servers.json`；★设置页**不另存一份服务器条目**）、连接默认值、外部资源目录（`SGS_ART_DIR`）、窗口/缩放说明。
- **账号安全 tab**：**① 账号信息**（账号 / 积分 / 账号 ID / 服务器，账号 ID 来自 `queryProfile(0)`，只在切到本 tab 时拉一次）；**② 修改密码**（旧密码 / 新密码 / 确认密码 +「确认修改」+ 失败码说明）→ `changePassword()`（框架 0x0016）；改密成功后 token 吊销并强制重登（5.3）；**③ 会话（退出登录）**。★**本 tab 是账号信息与安全（改密 / 退出登录）的唯一承载处**；**「切换服务器」唯一入口在「连接」tab**（2026-11-16 用户定稿：服务器切换属于连接配置，不放在账号安全里，避免两处入口）；首页玉牌、玩家资料页都不再放这些入口；改密表单必须走标准窗体布局（标签列宽按字号反算 + 标签 `elide` + 输入框固定上限宽），否则「确认密码」会被右侧输入框盖掉（V5-21a）。
- ★**心跳间隔与超时不提供设置项**（12.2 配置一致性红线：写入 `client_config.json`，不允许覆盖）；服务器条目走 `servers.json`，其余 UI 偏好走 `QSettings` 持久化，切换主题 / 音量不重发任何协议。

### 11.4 多分辨率与自适应（F-51）

- 基线 1280×800；所有尺寸经 `SgsTheme` 缩放；窗口可最大化/全屏（`F11` / `Alt+Enter` 切换全屏，最大化走系统标题栏）；最小可用尺寸 1024×640（低于该值提示）。
- 字体：中文优先内嵌字体（`resources/fonts/`），缺失回落系统字体（无头 / 服务器环境常见缺中文字体，需显式兜底）。
- **渲染后端自动降级（2026-11-18 补）**：启动时探测桌面 OpenGL 是否**真正可用**（`QOpenGLContext` 可创建、离屏表面可 `makeCurrent`、GL 版本 ≥ 2.0、非 `GDI Generic`）。可用 → `QQuickWindow::setSceneGraphBackend("opengl")`（硬件加速）；不可用（远程桌面 / 虚拟机 / 弱显卡 / 缺 WGL·EGL）→ **自动回退 `"software"`（CPU 软件光栅）**，绝不硬撑导致黑屏或挂起。手动覆盖 `SGS_RENDER_BACKEND=opengl|software|auto`（默认 `auto`）；`--dump-render` 输出 `render.opengl / render.gl.version / render.backend / render.reason`，`--dump-shot` 同时输出实际 `shot.api` 供验收脚本互相印证。

#### 11.4.1 自适应落地分工

- 设计基准视口 **1280×800**、最小可用 **1024×640**；四区几何公式、断点表、缩放因子 `s`、宽高比保护与 `dp` 口径统一见 **4.5.5**（F-51 的几何部分在第 4 章骨架阶段即已落地）。
- 本章负责窗口最大化 / 全屏行为、**字体兜底**与验收集合；不在本章另写一套区域尺寸。
- ★四区比例与 `s` 是**两个独立量**：改窗口大小只重排区域几何，不改字号以外的控件内部结构；`SgsTheme.reduceMotion` 只影响动效，不改变任何几何（3.8.3）。

#### 11.4.2 桌面端适配结论与移动端移植障碍

**A. 桌面端不同尺寸：具备，且是本期唯一验证目标**

| 维度 | 现状 | 结论 |
|---|---|---|
| 逻辑视口 | 基准 `1280×800`、最小 `1024×640`，四档算例 1024×640 / 1280×800 / 1600×900 / 1920×1080 | ✅ 已定义 |
| 区域几何 | 对局页四区公式（4.5.5）+ 非对局页 `panelW/cardW/lobbyW` 公式与断点（4.5），全部 `clamp + 比例`，无写死 420/240/300 | ✅ 已定义且通过 V3-18 / V4-19 / V11-5 验收 |
| 内部响应式 | `s = clamp(min(W/1280,H/800),0.80,1.60)` 只管字号/描边/圆角/图标；`SgsTheme.dp()` 单一入口；手牌区弹性列 + 层叠重叠压缩（8.5.1）；座位 `seatW` 按视口 + `stage` 禁入矩形实时求解（8.1.3） | ✅ 已定义，内部元素能随区域尺寸重排 |
| 宽高比保护 | `W/H>2.0` 留 letterbox；`W/H<1.25` 座位切 2 排降级（4.5.5 断点表） | ✅ 已定义 |
| 窗口行为 | 最大化 / 全屏 / 拉伸走同一套公式，不做全屏专用布局；字体缺中文回落（11.4.1 / V11-6） | ✅ 已定义 |
| **高 DPI 缩放** | `apps/sgs_qt/main.cpp` 已在构造 `QGuiApplication` **之前**设置 `Qt::AA_EnableHighDpiScaling` / `Qt::AA_UseHighDpiPixmaps`，并用 `PassThrough` 舍入策略（125% / 150% 不被四舍五入）；渲染后端探测与软件回退见 11.4 | ✅ **已实现并验收**（3.1 / F-78 / V3-22 / V11-10 / V11-13） |

> **结论**：桌面端不同尺寸的**自适应设计已完备**；高 DPI 属性、全屏快捷键与渲染后端自动降级均已落地并通过自动验收，本期先按桌面端验证，符合当前项目进度。

**B. 后期编译成移动端应用：架构无障碍，工程与交互有 8 项待办**

架构层**没有障碍**：Qt 5.15.2 LTS 原生支持 Android / iOS，`QGuiApplication` + QML + `Qt Quick Controls 2` 可跨平台编译；`modules/game`、`sgs_core`、`libs/galaxy_client_sdk` 均为纯 C++ 无平台依赖；QML 零规则（1.3）、全部几何走公式、配色走主题包，理论上换视口即可跑。**但以下 8 项当前完全空白，后期必须补，否则不能直接出包**：

| # | 障碍 | 现状 | 后期动作 |
|---|---|---|---|
| 1 | 构建链 | `sgs_qt/CMakeLists.txt` 只有 `find_package(Qt5 5.15.2 COMPONENTS Core Network WebSockets Gui Qml Quick QuickControls2)` + `qt5_add_resources`，无 Android toolchain / `androiddeployqt` / `AndroidManifest.xml` / iOS `Info.plist` / 签名 | 新增移动端 target 与部署脚本，桌面 target 不动 |
| 2 | 权限与生命周期 | 无 `INTERNET` 权限、无 Android 后台/息屏/前后台切换处理、无 iOS 后台音频会话 | 补 manifest 与 `QGuiApplication::applicationStateChanged` 挂接断线重连 |
| 3 | **最小视口冲突** | 最小可用 `1024×640`；手机竖屏常见 `360×640` / `393×852`，按现有公式 `chatW` 下限 220 → `centerW=140`，座位无法排布 | 新增「紧凑形态」断点：聊天区改抽屉、用户区改上下两行、座位改 2 排；**不改桌面公式**，新增一套移动端几何 |
| 4 | 缩放因子下限 | `s` 下限 0.80，手机上恒取 0.80，字号仍偏大 | 移动端 `s` 下限降到 0.62，并引入 `SgsTheme.compact` 紧凑令牌 |
| 5 | **触摸交互** | 交互全部是「点牌 → 点目标 → 确定」，无长按拖牌、无长按看描述、无滑动手势（8.9 已登记预留） | 补 `DragHandler` 等价手势，**走同一条 `answerAsk()`**，不新写规则 |
| 6 | 返回键 / 安全区 / 键盘 | 无 Android back 键映射、无刘海/安全区 `Screen` 适配、无虚拟键盘遮挡输入框处理 | 补返回键二次确认（对局中=逃跑，4.5.5）、安全区 padding、输入框避让 |
| 7 | 资源与字体 | `resources.qrc` 内嵌中文字体、`images/heroes/**` 大图、音频；移动端包体积与内存预算未评估；`SGS_ART_DIR` 外部目录在移动端应用私有目录中的路径不同 | 补资源分级裁剪、`assets:/` 查找分支（G-07 的 `sgs_find_data_file` 增一级） |
| 8 | 音频后端 / 高 DPI | 移动端音频焦点、来电打断、采样率后端未处理；`devicePixelRatio` 2–3 | 补音频焦点；高 DPI 属性桌面端已落地，移动端按平台复核 |

**C. 本期不改实现计划，只落 5 条预留约束**（防止后期大改程序）

1. **逻辑像素纪律**：全部尺寸走 `SgsTheme.dp()` / 比例公式，禁止任何物理像素、`Screen.pixelDensity` 自行换算（3.1）。
2. **无鼠标专属能力**：所有交互必须有触摸等价路径（点按 ↔ 长按拖牌、hover ↔ 长按），且共用同一 `answerAsk()` 与 `SgsAudio.play()`。
3. **几何参数化**：对局四区、座位分区、手牌溢出、面板尺寸全部是 `W/H/N` 的函数，不得出现只在 1280×800 成立的坐标常量（8.1.4 数值表只作验收基准，不是硬编码）。
4. **资源路径单一入口**：位图 `image://sgs/`、音频 `SgsAudio.play()`、数据 `sgs_find_data_file()`、主题 `SgsTheme.loadTheme()`；移动端只需在四个入口内增平台分支，页面零改动（3.4 / 3.9 / 2.3 / 3.8.7）。
5. **位图白名单不放宽**（3.6）：移动端也不引入背景图/按钮贴图，全站自绘，避免多套分辨率图。

> **本期范围**：桌面端（1.5 实施顺序）；移动端列为后期独立里程碑，本章登记障碍与预留约束，本期不交付移动端代码与验收项。

### 11.5 验收步骤

| 编号 | 验收项 | 方法 | 通过判据 | 自动/人工 |
|---|---|---|---|---|
| V11-1 | 结算数据 | 见本节 | 一局结束后结算面板胜负阵营、逐座位身份、积分增减、逃跑标记与 `GameOverPush` 一致 | 自动+人工 |
| V11-2 | 多局循环（普通场） | 见本节 | 结算后点"返回房间"→ 自动准备 → 房主开局 → 第二局正常开始 | 自动+人工 |
| V11-3 | 多局循环（PVE） | 见本节 | 结算后点"再来一局"→ 重新创建会话并自动开局；无"返回房间"入口 | 自动+人工 |
| V11-4 | 设置项 | 见本节 | 连接默认值持久化；录像开关生效；**无**心跳相关设置项 | 自动+人工 |
| V11-5 | 分辨率 | 见本节 | 1024×640 / 1280×800 / 1600×900 / 1920×1080 四档尺寸下布局无重叠、无截断、手牌可完整操作；四区几何按 4.5.5 公式、控件尺寸走 `SgsTheme.dp()` | 自动+人工 |
| V11-6 | 字体兜底 | 见本节 | 无中文字体环境下仍显示可读文本（回落系统字体，不出现方框乱码） | 自动+人工 |
| V11-7 | 比例常量唯一来源 | 改 `SgsTheme.ratio.hero` / `ratio.card` 后导出座位卡、本人武将框、手牌尺寸 | 三者尺寸自动跟随，无其它文件另写比例（8.2.3 / 3.1） | 自动 |
| V11-8 | 主题即时生效 | 设置页切换主题包后不重启打完一局 | 全页面配色同步变化、对局状态不重建、不重发协议（3.8.7） | 人工 |
| V11-9 | 音量持久化 | 改三组音量 / 静音后重启 | `QSettings` 回填正确；静音时不播波形但流程正常 | 自动 |
| V11-10 | **高 DPI 桌面适配** | 100% / 125% / 150% / 200% 缩放 + 双屏混合 DPI | `main.cpp` 已设 `AA_EnableHighDpiScaling` / `AA_UseHighDpiPixmaps`；四区几何按逻辑像素、文字清晰、无物理像素字面量 | 自动+人工 |
| V11-11 | 桌面响应式内部元素 | 四档窗口逐项测量手牌区/座位卡/大类大按钮/房间浮层/按钮组 | 内部元素随区域重排（弹性列、层叠压缩、seatW 重算、断点降级），无截断、无重叠、无写死 px | 自动+人工 |
| V11-12 | 移动端预留纪律（静态审查） | 审查 QML 是否含物理像素 / 鼠标专属 / 硬编码坐标 | 命中 0；拖牌等价手势与四个资源入口已登记；本期**不要求**移动端可运行 | 自动+审查 |
| V11-13 | **渲染后端自动降级** | 分别在「有可用 OpenGL」与「无 OpenGL（远程桌面 / 弱显卡）」环境启动；再用 `SGS_RENDER_BACKEND=opengl/software` 覆盖 | `--dump-render` 的探测结论与最终后端自洽：GL 可用 → `opengl`（硬件加速）；不可用 → `software`（CPU 光栅）且能正常出帧；覆盖值生效；全程不黑屏、不挂起 | 自动 |

---

## 12. 录像回放界面（F-49）

### 12.1 定位与形态

- 总体方案书 12.5 已定：`tools/sgs_replay_viewer` 为**面向人工**的图形化回放查看工具（S10 期做），`sgs_headless --replay` 只做无头批量对拍（S9 已完成）。
- **本文选定形态**：Qt Quick 实现，复用 `apps/sgs_qt/qml/pages/ReplayPage.qml` 与对局主界面的同一套组件（`SeatRing`/`HpBar`/`JudgeMark`/`EquipSlotView`…），独立可执行目标 `tools/sgs_replay_viewer`（与 `sgs_qt` 共享 QML 资源与 `modules/replay`）。
- 理由：与"Qt Quick 唯一 UI 技术栈"一致，避免引入第二套 Widgets 体系；共享组件保证"回放画面 == 实时对局画面"。

### 12.2 功能

- 打开文件（`*.sgsr`）：三版本（client/core/proto）**任一不匹配即拒绝加载并提示升级**（12.5），不提供降级策略。
- 播放控制：播放/暂停、倍速（0.5/1/2/4/8×）、单步（逐帧推进，1 帧 = 录像中的 1 条消息，含 Ask / 快照等控制帧）、按回合跳转（`TurnChangeEvt` 建索引）。
- 状态呈现：逐帧驱动 `apply_start/apply_event/apply_snapshot/apply_seat_state` 四件套，**回放不联网、不重新结算**。
- 校验：每帧比对 `state_fp`，**首个不匹配帧立即中止**并输出 `seq + 期望 fp + 实际 fp`。
- 导出：JSON 战报（12.5）。
- 视角：仅本人视角（`self_seat`），不提供观战视角（`fmt_version=2` 未定义）。

### 12.3 验收步骤

| 编号 | 验收项 | 方法 | 通过判据 | 自动/人工 |
|---|---|---|---|---|
| V12-1 | 回放一致 | 见本节 | 用客户端录制一局（GUI，或共用同一 `GameClient` 录制实现的无头端；普通场 + PVE 各一），查看器回放**每帧 `state_fp` 100% 匹配** | 自动+人工 |
| V12-2 | 控制功能 | 见本节 | 播放/暂停/5 档倍速/单步/回合跳转全部正确，跳转后状态与顺序播放一致 | 自动+人工 |
| V12-3 | 版本门禁 | 见本节 | 改 `SGS_CORE_VERSION` 后重新编译，打开旧录像被拒绝并提示升级 | 自动+人工 |
| V12-4 | fp 失配中止 | 见本节 | 人为损坏一帧 payload，回放在该帧中止并输出 seq 与两个 fp | 自动+人工 |
| V12-5 | 断线重连录像 | 见本节 | 录制期间人为断网 10 秒，回放能在 `SnapshotPush` 处重置并继续剩余帧 | 自动+人工 |
| V12-6 | 画面一致性 | 见本节 | 回放画面与实时对局使用同一批组件（人工审查确认无第二套实现） | 自动+人工 |

---

## 13. 客户端侧扩展落地手册（约束④ 的落地）

### 13.0 本章与其他文档的分工

扩展是**跨端**的事：加一个武将包，服务端要加数据、协议要评估、`sgs_core` 要加技能、录像要兼容、客户端 UI 要加图、无头端要能跑。如果每份文档都写一遍，必然分叉。

UI 侧扩展写在本章，总体方案书写总纲，两处以指针互相引用，不新增第 4 份文档。

| 文档 | 管什么 | 具体章节 | 回答的问题 |
|---|---|---|---|
| **《三国杀卡牌游戏总体开发方案书》** | **能力与契约层**：新增一个包要动哪些模块、协议要不要递增、录像怎么兼容、AI 怎么接 | 第 13 章「S10 后续扩展路线」的**扩展项影响矩阵** + **8.15 六步接入 SOP** | "这个扩展**要不要做、影响哪些模块**" |
| **《三国杀客户端UI开发方案书》（本文）** | **客户端落地层**：UI 要改哪些文件、无头端要加什么开关、两者怎么同步 | **本章 13.1–13.5** | "这个扩展**客户端具体怎么改**" |

**引用规则（避免两处重复维护）**：

1. **总体方案书「扩展项影响矩阵」的"UI 影响"列，一律改为指针**——只写一句"见《UI开发方案书》13.1 对应行"，**不在这里写具体 UI 改动**（写两句就会分叉）；
2. **本文 13.1 的每一行都反过来标注总体方案书的对应行**，形成双向可追溯；
3. **无头端扩展写在本文 13.2**——因为无头端（`apps/sgs_headless`）与 GUI（`apps/sgs_qt`）**共用 `modules/game`**，两者的扩展必须**同一次改动里同步**，写在一起才能说清"如何同步"；
4. **新增的扩展项**先在总体方案书矩阵里加一行（能力/协议/录像维度），再在本文 13.1 加一行（UI 维度），**两处必须同 PR**，由 13.5 的 EXP 用例兜底。

> ★**一句话记忆**：**总体方案书管"能力"（能不能、影响谁），UI 方案书管"落地"（改哪些文件）**。凡涉及协议/录像/服务端/AI 的，去总体方案书；凡涉及 QML/`GameClient`/无头端 CLI 的，来本文。

---

### 13.1 UI 侧扩展落地清单（新增武将 / 卡牌 / 模式时改什么）

**总原则：绝大多数扩展在 UI 侧应该"零代码 + 只加资源"。下表每一行都给出"预期改动量"，若实际改动超出预期，说明前面某章的准则被违反了（属缺陷，不是正常扩展）。**

| 扩展项 | 服务端/协议侧（见总体方案书 13 章矩阵） | **UI 侧必做** | **UI 侧禁止做** | 预期改动量 |
|---|---|---|---|---|
| **新增武将（同包扩充）** | `heroes_standard.json` 加条目 | 加图 `images/heroes/<pack>/<id>__<pack>.png` | 改任何 QML / 改 `GameClient` | **仅加图**（无图也能跑，走占位） |
| **新增武将包（风/火/林/山/SP）** | 新 `heroes_<pack>.json` + 技能注册 + `hero_packs` 加键 | 加图目录 `images/heroes/<pack>/`；数据文件随 `sync_sgs_core.sh` 自动进客户端 | 在 QML 里写死任何武将名/技能名 | **仅加图 + 加数据** |
| **界限突破（同名武将新版本）** | `hero_id` 升级 `<base>@<pack>`；`hero_version_policy`；录像 `fmt_version` 2→3 | `SgsArtProvider::findHeroFile()` 已按 `@`→`__` 映射到 `images/heroes/<pack>/<base>__<pack>.png`，**零改动**；该包无图时占位显示（中文名 + 势力），**不回退 `standard` 图**；选将候选由**服务端按 `hero_version_policy` 下发**，客户端不自行判断版本，候选中文名自带版本（如「关羽·界限突破」），选将页 `Text.Fit` 完整显示不截断 | 把 `guanyu@jxts` 错映射到 `guanyu@standard` 的图（EXP-04 专测） | **仅加图** |
| **新增卡牌（同包扩充）** | `cards_standard.json` 加条目 | 加图 `images/cards/<pack>/<code>.png` | 改 `CardFrame` | **仅加图** |
| **新增卡牌包（军争等）** | 新 `cards_<pack>.json` + 效果注册 + `card_packs` 加键 | 加图目录 `images/cards/<pack>/`；新卡牌描述随 `cards_desc_*.json` 同步 | 在 QML 里按 `code` 写 `switch`（应一律走 `nameCn`） | **仅加图 + 加数据** |
| **新增装备类型/槽位** | 新增 `CardType` / `EquipSlot` 枚举值并扩容 `equip_slots` | `EquipSlotView` 按后端 `equipSlots` **数组长度渲染**，槽位徽标取每槽 `slotLabel`；`GameClient` 的槽数由 `sizeof(ps.equip_slots)` 推导，标签表用 `static_assert` 与核心槽数对齐——新增槽＝核心枚举加一行 + 客户端标签表加一行 | 在 QML 里写死槽数与槽位标签 | **核心加一行枚举 + 客户端加一行标签**（数量不一致编译期报错） |
| **新增势力（晋/神/魔）** | `sgs::Kingdom` 已有 6 值；proto 需补枚举（S-6） | `SgsTheme.kingdomColorTable` 加一项（所有显示势力处统一走 `kingdomColor()`，未登记回落 `color.disabled` 灰底）；数据层由 `client_extra_data.cpp::kingdomDisplay()` 对未知势力回落「?」，座位/武将框的势力字取 `kingdomName` 首字，数值徽标走 `SgsIcons.kingdomGlyph()`（未登记返回空串，不崩） | 让未知势力崩溃/错位 | **加一行色值**（未加则显示"?"灰底，不崩） |
| **新增 Ask 类型** | AskType 末尾追加 | 落 `GenericAskPanel`；**可选**再登记专用面板 | 让未知类型渲染空白 | **零改动**（可选优化） |
| **新增事件码** | `EVT_*` 追加 | `FxRegistry` **可选**登记；未登记自动忽略 | 让未知事件报错 | **零改动**（可选优化） |
| **新增玩法模式（1v1/欢乐成双）** | 新 `mode_id` + `IModeRules` 实现 + `GameMode` 注册 | `0x1040` 模式清单自动出现（无需改 QML/C++）；在 `resources/config/mode_ui.json` 增一行场次配置（`category` / `shortName` / `order` / `roomCategory` / `exposed`），大厅页签即由该配置展开；`SeatRing` 按 `seat_count` 自适应；新流程（禁将/换将）落 `GenericAskPanel` | 在 QML 里 `if (modeId == "xxx")` 做布局分支 | **仅加一行数据配置**（布局走 seat_count，不走 mode_id） |
| **新增身份（如 3V3 的先锋/大将）** | `RoleId` 追加 | 四处**纯数据表**各加一行：`RoleBadge._roleColors`（底色）、`SgsIcons.roleGlyph()/roleName()`（单字与全名，未登记回落「？/未知」）、`ResultPage._roleTable`（结算身份名/色）、`i18n.js::roleNameMap`（战报文案） | 写死主/忠/反/内四色，或在布局里按身份分支 | **加四行表项**（均为数据，不改布局） |
| **新增结算维度（新胜负方）** | `winner_side` 追加 | 结算页文案表加一项 | 写死四种胜负 | **加一行文案** |

**★红线（本表通用）**：UI 侧**任何** `switch/if` 都不得基于**游戏内容**（具体武将 id、卡牌 code、模式 id、技能 id）分支；只允许基于**结构**（`seat_count`、`ask_type`、枚举值、是否为空）分支。违反即为"数据驱动准则"被破坏，评审直接打回。

**数据目录扩展的自动聚合（一次性落地，后续加包零改动）**：

- `modules/game/src/client_extra_data.{h,cpp}` 在 `sgs_load_game_data()` 之后扫描数据目录：
  - `heroes_*.json`（跳过 `heroes_standard.json`）→ 追加进 `heroCatalog()`；`heroInfo()` / `heroSkills()` 对新增包与 `guanyu@jxts` 这类版本化 id 生效，并按 `<base>` 回落基础武将的名字 / 势力 / 血量；
  - `cards_*.json`（跳过 `cards_standard.json` 与 `cards_desc_*`）→ 计入 `cardCountOfPack()`；
  - `cards_desc_*.json`（跳过 `cards_desc_identity.json`）→ 供 `cardDesc()` 拼 tooltip，缺描述时 UI 降级为只显牌名。
- 以上仅为 `GameClient` / `MockGameClient` **共用**的内部聚合层，**不进协议、不改公共契约**；新增包只加数据文件与图，QML 零改动。
- C-08 建房 / 快速加入的 `category` 由 `config/mode_ui.json` 的 `roomCategory` 字段声明（`SgsModeUiPolicy::roomCategoryOf()` 读取）；PVE 模式 id 由白名单结构推导（`defaultPveModeId()`：非 `placeholder` 且未暴露 `roomName`），QML 不得写死 `"sanguosha_identity"` / `"identity_pve"`。

### 13.2 无头端（`sgs_headless`）扩展落地清单

**归属**：无头端与 GUI **共用 `modules/game`**（`GameClient` / `AutoPlayDriver` / `RoomFlowDriver`）。任何能力扩展，**两端必须同一次改动同步**——否则就会出现"无头能跑但 GUI 绑不上"（或反之），正是用户担心的"无头模式功能扩展后界面能否同步更新"。写在同一章才能把同步机制说清楚。

#### 13.2.1 无头端能力清单

| 能力 | 载体 | 说明 |
|---|---|---|
| 自动对局 `--auto-play` | `modules/game/src/auto_play_driver.cpp`（`AutoPlayDriver`） | 自动应答所有 Ask |
| 房间流程 `--room-role host/guest` | `modules/game/src/room_flow_driver.cpp`（`RoomFlowDriver`） | 建房/加入/准备/开局 |
| 批量武将测试 | `tests/batch_heroes.py` | 按武将批量跑局 |
| 判定测试 | `tests/judge.py` + `golden_cases.json` | 黄金用例 |
| 回放对拍 `--replay` | `modules/replay` | 逐帧 `state_fp` 对拍 |
| 录像录制 | `GameClient::enableRecording()` | |
| 结构化事件日志 | `--json-log` / `setEventLogPath()` | 判定脚本唯一数据源 |

#### 13.2.2 扩展时的同步机制（★核心）

```
新增能力 X
   ↓
① 先落 modules/game（唯一实现处）
   · GameClient：新增属性/信号/Q_INVOKABLE（只增不改）
   · MockGameClient：同签名补齐（★强制，否则 GUI 联调不了）
   ↓
② 无头端暴露 CLI 开关（apps/sgs_headless/main.cpp）
   · 新增 --xxx 参数 → 转发到 GameClient
   · ★同时进 tests/ 的自动化脚本
   ↓
③ GUI 端按需绑定（apps/sgs_qt/qml）
   · 已有属性自动可见；新能力追加绑定
   · ★若该能力"无头有但 GUI 不该有"（如批量跑局），GUI 不绑即可
   ↓
④ 两端契约一致性脚本断言（`tests/check_s10_ch13.py`，由第 14 章回归清单统一执行）
   · GameClient 与 MockGameClient 签名一致
   · 无头回归不回归
```

**三条同步纪律**：

1. **能力只在 `modules/game` 实现一次**——无头端与 GUI 端都只是"调用方"。禁止在 `apps/sgs_headless` 里写业务逻辑（否则 GUI 拿不到）。
2. **`MockGameClient` 必须与 `GameClient` 同 PR 同步**——这是"GUI 可与无头并行开发"的前提（阶段 A 的 Mock 联调就靠它）。
3. **无头端新增 CLI 后，必须同步进 `tests/` 脚本**——否则能力存在但无人回归（黑盒测试红线：所有测试走自动化脚本）。

#### 13.2.3 无头端扩展清单（按扩展类型）

| 扩展项 | 无头端必做 | 说明 |
|---|---|---|
| 新增武将 | `tests/batch_heroes.py` 的武将列表加条目；`golden_cases.json` 按需加用例 | 自动跑批量对局 |
| 新增卡牌 | `golden_cases.json` 加该卡的判定用例 | |
| 新增技能 | `judge.py` 的 L1/L2/L3 断言按 `skill_id` 归因（事件已带 `skill_id`，见 T-2） | **零改动**即可归因 |
| 新增 Ask 类型 | `AutoPlayDriver` 加该类型的应答策略（**取首项**为默认） | 不加则落默认策略，可能非最优但不崩 |
| 新增玩法模式 | `apps/sgs_headless/main.cpp` 的 `--mode <mode_id>` 接受任意 id，解析后经 `GameClient::setModeId()` / `RoomFlowDriver::setModeId()` 下发（驱动本身不解析 CLI）；`tests/` 加该模式的回归局 | ★1v1/欢乐成双的**禁将/换将**流程需 `AutoPlayDriver` 专门支持 |
| 新增协议字段 | `sgs_decode_*` 系列解码同步；`--replay` 对拍仍须 100% | |
| 观战（S10） | 新增 `--spectate <roomId>` 角色；**不参与 Ask**（服务端对旁观者回 10024） | 复用 `AutoPlayDriver` 的空实现即可 |

### 13.3 界面"同步更新"的保证机制

用户关切的原话："后期无头模式功能扩展后，要求界面同步更新，能否做到适配？"

**答案：能。保证机制是下面四条，缺一不可。**

| 机制 | 做法 | 违反后果 |
|---|---|---|
| **① 单一实现处** | 所有能力只在 `modules/game` 实现，无头与 GUI 都是调用方 | 无头加了能力，GUI 没有 → 两套逻辑分叉 |
| **② 契约只增不改** | 属性/信号/`Q_INVOKABLE` 只追加，不删不改语义 | GUI 旧绑定失效 |
| **③ Mock 双实现** | `MockGameClient` 与 `GameClient` 同签名，GUI 可脱离服务端开发 | GUI 与无头无法并行，串行拖长工期 |
| **④ 一致性脚本** | `tests/check_s10_ch13.py` 的契约脚本（由第 14 章回归清单统一执行）：枚举 `GameClient` 的公开契约，断言 `MockGameClient` 全覆盖 | 静默漂移，GUI 联调时才炸 |

**"同步更新"的实际工作流**（以新增【铁索连环】为例）：

1. 服务端：`sgs_core` 加卡 + 加 `chained` 置位逻辑（总体方案书矩阵加一行）
2. 协议：无需新消息（`EVT_CHAINS=13` 已存在）
3. `modules/game`：`chained` 已在 `PlayerListModel` 中（**零改动**——因为字段早已透传）
4. 无头端：`golden_cases.json` 加连环用例（**只加数据**）
5. GUI：**零改动**（`StatusMarks` 早已渲染 `chained`，只是之前没数据）

→ **这就是"同步更新"的理想形态：服务端补齐后，客户端两端要么零改动，要么只加数据/资源。**

### 13.4 演练用例（每个扩展上线前必跑）

| 编号 | 演练 | 操作 | 通过判据 |
|---|---|---|---|
| EXP-01 | 加玩法模式 | Mock 注入 `mode_id="sanguosha_duel"`、`min_seats=2/max_seats=2`，并在 `mode_ui.json` 增一行场次配置（数据） | 大厅自动出现「单挑场」页签；人数下拉只有 2；`SeatRing` 2 人布局正确；**QML/C++ 零改动**（只加一行数据配置） |
| EXP-02 | 加武将包 | 数据目录加 `heroes_feng.json`，选将候选中出现新武将 | 选将面板显示新武将（无图则占位：中文名+势力）；对局中武将框与技能区正确 |
| EXP-03 | 加卡牌包 | 数据目录加新卡（新 `code`、新 `CardType` 组合） | 手牌区显示新卡（无图占位）；判定/装备区正确；tooltip 有描述或降级只显牌名；**无崩溃** |
| EXP-04 | 界限突破 | Mock 注入 `hero_id="guanyu@jxts"` 且 `images/heroes/jxts/` 无图 | 占位显示新版本中文名（如「关羽·界限突破」）；**不得**错显 `guanyu@standard` 的图 |
| EXP-05 | 新增 Ask 类型 | Mock 推 `ask_type=0x40`（`MOUYI`）且带 `options` | `GenericAskPanel` 渲染并可正确提交；服务端（若已支持）不回 `10021` |
| EXP-06 | 新增事件码 | Mock 推 `evt=99` | 界面忽略、不报错、对局继续 |
| EXP-07 | 观战开关 | `roomInfo.allow_spectate=false`（本期基线） | 大厅房间行的**「旁观」入口**（`ModeLobbyPage` 操作列第二个按钮）**不显示**；置 true（Mock）时入口出现。入口定义只到"可见性"：观战席位真链路属 S-11，入口显示时仍为禁用态并给出中文说明 |
| **EXP-08** | **UI 零内容分支（★新增，守 13.1 红线）** | 静态检查全部 QML：检索对具体 `hero_id` / 卡牌 `code` / `mode_id` / `skill_id` 的字面量分支 | **命中 0**（允许出现在 `theme` 的展示映射表与 `i18n.js`，但禁止出现在布局/分支逻辑里） |
| **EXP-09** | **Mock 契约同步（★新增）** | 跑契约一致性脚本 | `GameClient` 的每个 `Q_PROPERTY` / `Q_INVOKABLE` / signal，`MockGameClient` 均有同签名实现；新增能力未同步即 FAIL |
| **EXP-10** | **无头端能力同步（★新增）** | 新增一个能力后，检查 `apps/sgs_headless` 的 CLI 与 `tests/` 脚本 | 能力在无头端有 CLI 开关，且至少一条自动化脚本覆盖；GUI 侧可见（或明确登记"GUI 不绑"） |

### 13.5 验收步骤

| 编号 | 验收项 | 方法 | 通过判据 | 自动/人工 |
|---|---|---|---|---|
| V13-1 | 扩展演练全集 | 逐项跑 13.4 的 EXP-01…EXP-10 | 10 项全绿；新增模式 / 武将 / 卡牌 / 界限突破 / Ask 类型 / 事件码 / 观战开关均按判据呈现，**UI 代码零改动**（数据驱动）。★EXP-09 的判据是 **`GameClient ⊆ MockGameClient`**：第 12 章回放 API 在 Mock 中为同签名「不可用」镜像（`replayErrorCode=1`），Mock 多出的诊断方法不判失败 | 自动+人工 |
| V13-2 | UI 零内容分支（EXP-08） | 静态检查全部 QML，检索 `hero_id` / 卡牌 `code` / `mode_id` / `skill_id` 字面量分支 | 布局 / 分支逻辑命中 0；仅允许出现在主题展示映射表与 `i18n.js` | 自动 |
| V13-3 | Mock 契约同步（EXP-09） | 契约一致性脚本 | 新增能力的 `Q_PROPERTY` / `Q_INVOKABLE` / signal 在 `MockGameClient` 均有同签名实现；未同步即 FAIL | 自动 |
| V13-4 | 无头端能力同步（EXP-10） | 检查 `apps/sgs_headless` CLI 与 `tests/` | 新能力有无头端 CLI 开关 + ≥1 条自动化脚本；GUI 侧可见或明确登记「GUI 不绑」 | 自动+人工 |
| V13-5 | 两文档同步（13.0 / 13.3） | 比对总体方案书「UI 影响」列与本文 13.1 | 总体方案书一律为指向本文 13.1 的指针，无第二份重复定义；同 PR 修改 | 自动+审查 |

**本章自动化落点（与代码同批维护）**：

- L1 静态：`examples/sanguosha_client/tests/check_s10_ch13.py`（13.1 符号可追溯、EXP-08 零内容分支、EXP-09 头文件契约差集、EXP-10 CLI 覆盖、本章文档关键字）。
- L2 运行期：`examples/sanguosha_client/tests/check_s10_ch13_runtime.py`（只跑安装产物；EXP-01…EXP-07 / EXP-09 的 `--dump-*` 与 `--ask-auto-submit` 硬断言；证据落 `examples/build-release/sanguosha_client/ch13_verify/`）。
- 人工项与过关标准见 `examples/sanguosha_client/docs/S10_ch13_测试与验收.md`；**未执行 = 未通过**，BLOCKED 必须写明依赖章节。

---

## 14. 验收体系与实施纪律

### 14.1 三层验收

| 层 | 手段 | 承担内容 | 位置 |
|---|---|---|---|
| L1 静态检查（可脚本、可 CI） | Python 脚本扫源码文本（**不链接 C++、不起服务端**，1.5 第 5 条） | 目录规范、无违规位图、QML 无规则表达式、契约一致性（GameClient vs Mock）、QML 无 `qrc:/art` 字面量、无写死人数/血格；**第 2 章 V2-3…V2-25 可静态判定项由 `check_s10_ch2.py` 承担，文案四表差集由 `check_i18n_keys.py` 承担**（两者合并为一次运行） | `examples/sanguosha_client/tests/` |
| L2 黑盒自动化 | 既有 `test_s9_all.py`（**必须带 `--server-bin/--cwd/--headless`**）+ UI 静态检查脚本 | 契约脚本全绿、无头回归不回归（整局 + 录像逐帧 `state_fp` 对拍 + 三版本校验）、GUI 冒烟（Qt Test 模拟点击） | 同上 |
| L3 人工审查 + 真机核对 | 清单式结论写进本文档对应章节的验收步骤 | 黑盒测不到的渲染正确性、动效手感、布局美观、规则不泄漏到 QML | 登记在本文各章 V*-x 与审查清单；**每章 L3 结论是 1.5.1 门禁的必备签字项** |

- **★禁止新增白盒测试代码**（1.5 第 5 条）：不建"链接 `sgs_core`/插件内部函数断言内部状态"的测试或 CMake test 目标；不引入 gcov/lcov。
- **测试执行在开发环境完成**：L1 静态检查、L2 黑盒自动化、L3 人工审查三层结论均须登记，未跑完不得进入下一章门禁（14.10）。

### 14.2 GUI 冒烟（CI 轨②）

- 环境：`QT_QPA_PLATFORM=minimal`（或 `offscreen`）启动 `sgs_qt`（12.8 阶段 C 已定）。★**Windows 脱离 MSYS2 的前提**：`windeployqt-qt5 --release --no-angle` 默认只落 `platforms/qwindows.dll`，必须再把 `D:\360Downloads\msys2\ucrt64\share\qt5\plugins\platforms\qminimal.dll` 与 `qoffscreen.dll` 复制进客户端安装根 `bin/platforms/`，否则报 `Could not find the Qt platform plugin "minimal"`；只验「能启动不崩溃」时也可不设 `QT_QPA_PLATFORM`，直接用原生 `windows` 插件。
- 最小对局：用安装产物等价诊断链（`--page` / `--mock-pve` / `--ask-auto-submit` / `--dump-text` / `--dump-shot`）完成"登录 → 建房/人机 → 开局 → 应答若干 Ask → 结算"，不新增 Qt Test 目标（与 14.1 禁止新增白盒测试同口径）。
- ★**无头轨优先**：无头模式（`sgs_headless`）承担全部逻辑回归；GUI 轨只做"启动 + 最小点击链路"，不重复逻辑回归。

### 14.3 CI 分层（沿用 12.6 B19 并扩展 UI 项）

| 档 | 内容 | 耗时 |
|---|---|---|
| 每提交 | 无头最小冒烟 + 普通场 1 局 + PVE 1 局 + 录像回放对拍 + 三版本校验 + Ask 一致性断言 + **第 2 章 L1 静态验收（`check_s10_ch2.py`，35 项）全绿** + **UI 静态检查脚本全绿** + **GUI 启动冒烟（minimal）** | ≤ 2 分钟 |
| 夜间 | 无头 50 局（普通场 8 人 / PVE 5 人 / 边界 3·8 人）+ 压测 + **GUI 脚本化最小对局** | ≤ 30 分钟 |
| 发布前 | 无头 500 局 + 全武将遍历 + **全 AskType 面板人工核对登记** + **多分辨率人工核对** + 长稳 24h | — |

### 14.4 构建与编译验证（正式 Release 工作流）

编译验证统一按《三国杀卡牌游戏总体开发方案书》**2.6.1 阶段五**的正式 `Release` 构建执行：配置、编译、链接、安装全流程零错误零警告，且 `CMakeLists.txt` 无写死构建 / 安装路径（V4-29）。构建命令、标准路径与运行时布局**只在总体方案书 2.6.1 / 2.6.5 定义一次**，本文 1.5.1 第 3 / 4 章推进步骤与 V4-1 仅按章节号引用，本章只定义通过判据，不另设专用目录或独立检查流程。任一编译 / 链接 / 安装失败即本章验收 FAIL，按 14.10 门禁留本章修复并重跑本章全部 `VN-x`。

### 14.5 版本库与补丁纪律

- 未经用户明确同意，禁止 `git commit` / `git push`；源码目录改动仅留工作区（不进暂存区）。
- 本文与新增 UI 代码如需交付补丁，按三步生成：`git add -N .` → `git diff HEAD --binary > <源码目录之外>/sgs_<时间>_<序列号>.patch` → `git reset`；补丁以"下载卡片"提供。
- 临时文件、日志、构建产物一律不落代码目录与安装目录；审查与章节确认记录按 14.10 指定路径归档。

### 14.6 人工审查清单（L3，逐项登记结论）

1. QML 内无规则判断（检索 `ask_type` 数值分支、`sgs::`、`distance`、`attack_range`、卡牌 id 字面量）；
2. `modules/game/CMakeLists.txt` 无 Quick/Gui/Widgets；
3. `GameClient` 与 `MockGameClient` 契约逐项同名同签名；
4. `refreshPlayersFromState()` 只写模型不写 `state_`（G-04 不影响 fp）；
5. 新增字段已同步进 Mock 假数据；
6. 图片仅存在于 `images/heroes/**` 与 `images/cards/**`；
7. QML 未直接引用 `qrc:/art`；
8. 无心跳间隔/超时的 UI 覆盖项；
9. PVE 分支无 `roomDismissed()` 等待逻辑；
10. 应答构造未使用禁用下标（除三处白名单）。
11. QML 未直接把 `currentAsk.prompt` 绑到 `Text.text`（必须经 `i18n.js`）；
12. `qml/fx/` 内无规则类调用（不出现 `queryLegalCards/isCardPlayable/state`）；
13. `components/` 内组件不直接订阅信号（只接属性入参）；
14. 技能区只呈现"有哪些技能/叫什么/什么类型/描述"，**不呈现**"能否发动"的本地判断；
15. 新增 prompt / option_label 已同步登记进 `i18n.js`（对照服务端源码枚举）。

---

### 14.7 服务端待办清单（UI 侧已预留，等服务端实现后零改动生效）

若干"UI 想做但服务端暂无数据/未实现"的点。UI 侧**一律按降级方案实现并预留入口**，下列事项登记为服务端待办，实现后 UI **无需改动**（契约只增不改）。★**S-9 是缺陷修复不是功能延后**：按 1.3.1「官方标准优先」原则，服务端插件已实现 ≠ 实现正确；与官方标准冲突且主框架支持修正的必须补代码，降级只是并行开发期的临时形态。

| # | 服务端待办 | 现状 | UI 当前降级方案 |
|---|---|---|---|
| S-1 | 【铁索连环】卡牌 + 横置置位 | 卡牌未实现（32 个 code 不含 TIESUO），`chained=true` 零产生点 | `StatusMarks` 已实现渲染，Mock 验证，真实对局不验收（8.11.3） |
| S-2 | 翻面类技能（置 `flipped=true`） | 零产生点 | 同上 |
| S-3 | 拼点（`ASK_PLAY_CARD_PINDIAN` / `EVT_PINDIAN`） | 协议已定义，`sgs_core` 无实现 | `PindianFx.qml` 预留，不验收（V10-11） |
| S-4 | 牌堆 / 弃牌堆剩余张数下发 | 协议无任何字段 | UI 不显示总数（8.11.9，V8-21） |
| S-5 | `GameLogPush`（0x1112）补发送点 | `send_game_log_push()` 零调用点 | 走方案 B 本地生成（10.2）；另需 C-02 放行 `EVT_MESSAGE` 的其余 `msg_id` 才能把系统播报直接入框 |
| S-6 | proto `enum Kingdom` 补 JIN / DEMON | proto 只定义 4 值，`sgs::Kingdom` 有 6 值 | UI 未知势力显示"?"（V8-13） |
| S-7 | `USE_SKILL` 的 `option_skill_ids` 下发 | 与 G-10 同批（2.2） | `SkillPanel` 预留，`options` 为空降级通用面板 |
| S-8 | 【观星】牌堆顶排序的专用界面 | 选项下发已具备（G-09）；专用面板排期 S10.1 | `ReorderDeckPanel` 列 S10.1 |
| **S-9**（✅ **服务端缺陷 D-01，第 2 章已关闭**） | **Ask 状态未向其他座位广播 → 他人出牌倒计时 / 剩余时间不可见，不符合游卡官方标准**；按 2.7 C-06 展开补 `AskStatePush` 脱敏广播（定稿 0x1114）+ 协议 MINOR `1.2` + 客户端 `askState` + Mock 同步 | 基线 `issue_ask()` 只 `deliver_to_seat(decider_seat)`；★主框架能力齐备：`deliver_public()` / `broadcastRoom` 三重载 / `AskTimeoutPush` 已广播，**不是框架限制**；已在插件侧修复，主框架零改动 | ✅ **第 2 章已落地**：`encode_ask_state_push` 仅 field1..7、`issue_ask` 保留私有单播并新增 `deliver_public`、双端契约 / Mock 同步、L1 静态验收与无头回归全绿；V14-5 改为收口复核，第 8 章只剩 `SeatTimerBar` 绑定达标态与 V8-45/46 真机实调 |
| **S-10**（计划性延后，非缺陷） | 竞技场匹配 0x1082/0x1084/0x1086/0x1088 | 服务端无 handler、协议无定义；`identity_arena` 模式已注册（故仍出现在模式列表） | 客户端保留既有消息常量与属性不动；大厅「竞技场」页签内嵌 **`ArenaSoonPanel` 漂亮占位画面**（7.2，与 `MatchPage` `comingSoon` 同源），**不实现匹配交互**；S10 启用时复用 `MatchPage` 的 `pve` 几何换真人数据源，页面零改动 |
| **S-11** | **旁观席位与旁观加入链路**（官方房间行「旁观」可用） | `allow_spectate` 只是 `GameConfigBrief` 配置标志（`user_editable:true`，`0x1046` 可改、`ConfigChanged` 回执生效）；框架 `JoinRoom` 只能入座、`RoomListResponse` 无旁观字段、插件无 spectator 通道与旁观视角下发 | 房间行「旁观」禁用态 + 说明 Toast；房主配置面板「允许旁观」按真实能力可改（仅改配置，不代表旁观可用）；补齐后只启用按钮，页面零改动 |
| **S-12**（◐ **部分落地，第 6 章**） | 下发 `hero_packs[] / card_packs[]` | 系统锁定项只存 `sanguosha_rooms.json`（`hero_packs=["standard"]`、`card_packs=["standard","standard_ex"]`），`GameConfigBrief` / `QueryRoomRsp` / `ModeInfo` 均无字段 | 用将 / 用牌徽标走本地 `sgs_core/data` 的 `pack` 镜像并标注「本地规则基线，非房间下发」；在 `0x1042` / `0x1048` / `0x1040` **只增字段**后由 **C-10** 解码，只换一个绑定 |
| **S-13**（✅ **第 6 章已落地**） | 建房参数一次生效 | `onRoomCreated` 用 `build_default_config()` 重建 `rc->cfg_`，不解析 `metadata.play_time_sec`；`allow_chat` / `allow_spectate` 建房请求无字段 | 解析 `metadata` 的 `play_time_sec`（按 `validate_config()` 校验 15–90）与新增的 `allow_chat` / `allow_spectate` 键写入 `rc->cfg_`，**零协议改动**；到位后 **C-11** 的进房后补发停用，对话框与页面零改动 |
| **S-14**（✅ **服务端缺陷 D-02，第 6 章已关闭**） | **等待房未准备玩家倒计时未广播 → 全场看不到剩余时间，不符合游卡官方标准**；主框架 `broadcastRoom`（`IGalaxyService.h:55-57`，允许 room strand）与 `startTimer`（:66）**已具备**，插件 `deliver_public()` + 200ms room ticker 已就绪，属插件实现缺陷 | `room_on_tick` 已维护四个 deadline（120/15/180/120 秒）但未推送；`PlayerJoinEvt` / `AntiSquatEvt` 无时长字段 | 在 `room_on_tick()` 里按 deadline 算剩余毫秒，`deliver_public` 一条 `RoomTimerPush`（建议 0x104D），含 `kind(unready/grace/owner/offline)/seat/remaining_ms/total_ms`，200ms ticker 节流（跨 1s 或状态变化才推）；一律**相对剩余毫秒**，本地单调钟倒数，不做跨进程时钟对齐；由 **C-12** 解码后 6.3.2 达标态生效，页面零改动；**服务端主框架零修改**；✅ **第 6 章已合流并切达标态**：`RoomTimerEvt`(evt=11) 经 `broadcastRoom` 广播、200ms ticker 秒桶节流，C-12 解码后 6.3.2 达标态生效，V6-24 / M6-7 全绿；V14-7 改判第 14 章收口复核 |
| **S-15**（普通场服务端配置执行，非用户入口） | 点将 / 禁将 / 武将包 / 卡牌包、等级 / 积分准入、同 IP 禁止入房、VIP 高级房 | **主框架管道已具备**（`CreateRoomRequest.metadata` ≤4096B + `label` ≤256B 扩展键、`on_before_player_enter_room` global strand 同步 `return 0` 拒绝、`getScore`/`getScoresBatch`(:106/111)、`getPlayerIp`(:131)、`getPlayerProfile().metadata`；防作弊另已有 `SameIpMark`(evt=6) 与 `fled`）；插件 `setup_hero_selection()` 未读 metadata 禁将键、`hero_packs/card_packs` 仍是 `sanguosha_rooms.json` 系统锁定项、入房钩子当前只校验 PVE 占用 / 对局中 / 抓 IP | **普通场永久不增任何用户控件**（含禁用态）：服务端按管理员配置统一分配，插件补 `metadata` 键读取、候选池 / 牌堆过滤与入房积分校验；`hero_packs[]/card_packs[]` 下发由 **S-12 / C-10** 只换只读 `PackPanel` 绑定；积分拒绝给中文原因。**服务端主框架零修改**；UI 白名单见 6.1.0 / 6.2 |
| **S-16**（✅ **PVE 用户设置，第 7 章已落地**） | `PveCreateReq` 增 `hero_packs[] / card_packs[] / banned_heroes[] / preferred_hero`（建议 field 7–10），`PveCreateRsp` 回显实际生效值；`pve_create_session()` 给 `sgs::GameConfig.hero_packs/card_packs` 赋值，`setup_hero_selection()` 按禁将过滤候选池、点将保证本人候选含该武将 | 基线 `PveCreateReq{1..6}` 无这些字段；`sgs::GameConfig` 已有 `hero_packs/card_packs`（`engine.cpp:205 build_deck(cfg_.card_packs)` 已消费），`identity_rules.cpp:104/223` 候选池可过滤；`pve_create_session()` 构造 `gc` 时未赋包字段 | 插件自定义协议（**协议 MINOR**）+ 规则层 `sgs_core` 补齐，按 `sanguosha_rooms.json` 系统边界校验防越权启包；由 **C-13** 编码 / 解码后 7.1.2 的 6 类入口生效；**服务端主框架 `src/**`、`sdk/sdk-cpp/**`、`cmake/**` 零修改** |
| **S-17**（后续扩展，非本期） | `ModeInfo` 增 `ui_exposed_params[]`，把 6.1.0 的场次级入口白名单由服务端下发 | `handle_get_mode_info`(0x1040) 当前只返回 `mode_id/display_name/min_seats/max_seats/default_cfg`，白名单暂落源码树 `resources/config/mode_ui.json`（随安装以只读副本落到安装根 `config/`，总体方案书 2.6.5） | 补齐后 `SgsModeUiPolicy(mode_id)` 只换一个绑定，页面零改动；新增场次（新手 / 进阶 / 高分局）只需加 `sanguosha_rooms.json` 节点 + 白名单一行，**QML 与 C++ 零改动**（V7-10） |
| **S-18**（官方等待房换座，扩展项非缺陷） | 未准备前更换座次 | 主框架无**原生**换座消息，但 `CreateRoomRequest.metadata` ≤4096B、插件自定义 0x1xxx 消息与 `PlayerJoin/PlayerLeave` 推送管道齐备；插件当前未实现房间内座位重排与广播 | 等待页**不提供换座入口**（含禁用态），不做点不动的假入口（4.5.4 官方形态对标）；若后续补齐，只把 `PlayerListModel` 的 `seat` 重排绑定到座位卡，页面零结构改动；**服务端主框架零修改** |
| **S-19**（✅ **服务端缺陷 D-03，第 6 章已关闭，主框架零修改**） | **未准备倒计时到期后请离单人（含房主）、房间继续等待；房主离场后下一人自动接任；只有房间空了或 PREPARING 超时才自然解散**（游卡官方标准）。插件 `step_degrade()` stage 2 当前无条件 `push_room_dismiss()` + `g_api_->dismissRoom()` **主动解散整个房间**（`plugin_main.cpp:1520-1528`，插件内唯一主动调用点；`:2449` 的 `on_room_destroyed` 只是框架已销毁后的广播）；该分支与「未准备者是否房主」无关，`room_on_tick()` 两条分支（`:1557-1569` / `:1594-1601`）最终都落此处 | **主框架能力已完整具备、零修改**：`RoomEngine::leave_room()`(`room_engine.cpp:405-449`) 与 `kick()`(`:488-558`) 在 `was_owner && !now_empty` 时调 `Room::transfer_ownership()`(`room.cpp:134-151`，按 `join_order` 选新房主并 `fire_on_owner_changed`)、`now_empty → dissolve()`；`Room::on_prepare_grace_timer()`(`room.cpp:451-493`) 60s 掉线宽限自动移除并转移；`on_prepare_timer()`(`:496-507`) + `cleanup_expired_rooms()`(`room_engine.cpp:1165-1196`) 按 `prepare_timeout_minutes`(5min) 自然 dissolve；`on_before_player_leave_room`(`plugin_main.cpp:2593-2627`) PREPARING 放行、`on_player_leave_room`(`:2635-2678`) 清 `degrade_stage_` 与全部 deadline、`on_room_owner_changed`(`:2691-2710`) 推 `OwnerChanged(evt=7)`。★`kickPlayerFromRoom` 取 `currentCallerPlayerId()` 作踢人者且不可自踢(2016)，**ticker 不可直调**（`room_ctx.h:40-43`），故主路径走目标客户端 `leaveRoom()`、兜底走房主 `0x104E` | **删除 stage 2 的主动 `dismissRoom` 分支**，改为不主动解散 + 重推 `AskLeave(auto=true)`；到期 `deliver_public(RoomTimerPush(action=auto_kick))` + 点对点 `AskLeave(8,auto=true)` → **C-14** 目标自动 `leaveRoom()` → 单人离场、房主场景自动转移；不响应时 `KickSuggest(9,auto=true)` → 房主自动 `0x104E`（幂等 seq）；离线目标交框架 60s 宽限；`skip_kick_stage` 改为「房主无需 KickSuggest、直接重推 AskLeave」；**插件主动 `dismissRoom` 调用 = 0**；只增自定义 `action` / `auto` 位（MINOR），`src/**`、`sdk/sdk-cpp/**`、`cmake/**`、`proto/framework/*.proto` **零修改**（6.3.2 / V6-28 / V14-8）；✅ **第 6 章已合流并切达标态**（V6-28 / M6-8 普通玩家 / 房主 / 离线三态全绿），V14-8 改判第 14 章收口复核 |

> ★**配音 / 音频资源不列入服务端待办**：全部音频为客户端本地资源，由 `eventPushed` / 页面状态 / `currentAsk` 触发，不需要服务端下发任何字段；台词文本由可选 `subtitles.json` 或 `i18n.js` 提供，缺失即不显示字幕（3.9 / 10.5）。

---

### 14.8 服务端能力 ↔ 客户端 UI 落位

下表以服务端插件 `plugin_main.cpp::kHandlerTable`（20 条 handler）、`sgs_core/include/sgs/ask.h` 的 `AskType`（19 个）、`src/codec/game.hpp` 的 `EVT_*`（21 个）及无头客户端 `apps/sgs_headless/main.cpp` 的可执行流程为输入，列出对应 UI 落位。

| 维度 | 服务端 / 无头端实际能力 | UI 落位 | 覆盖 | 备注 / 前置 |
|---|---|---|---|---|
| 连接 / 账号 / 版本 | `connectToServer` / `login` / `loginOrRegister` / `registerAccount` / `logout` / SDK `VersionCheck` / `GameVersionBindPush` | `ServerSelectPage`(4.5.1) / `LoginPage` / `RegisterPage` / 5.1–5.2 两层版本门禁 / 首页个人中心（改昵称）+ 设置页「账号安全」tab（改密） | ✅ | `servers.json`（5.1）；账号按服务器隔离 |
| 模式 / 房间 / 建房 | `0x1040/1042/1046/104E/1044` + `0x1048` 11 类事件 + `RoomTimerPush`(S-14) + 框架 `createRoom(encrypted/password)/joinRoom(pwd)/quickJoin(category)/leaveRoom/setReady` + `broadcastRoom`/`startTimer`（主框架） ；`quick_join` 无匹配返回 `RoomNotFound(2001)` | `ModeSelectPage` 大类大按钮(6.1.1) / `ModeLobbyPage` 大厅三页签 + 房间浮层（加密·锁定·状态徽 / 密码弹窗 / 将池 / 无房引导建房） / 建房对话框含出牌时长·允许聊天·允许旁观·加密开关(6.2) / `RoomPage` 4.5.4 比例几何 + 座位卡 + `PlayerInfoCard` + `PrepareDeadlineBar` + `RoomInfoBar`（11 键 + 用将用牌徽标 + 同 IP 降级）+ 房间聊天 / 防占座单步直出（主动解散分支已删除）与倒计时广播达标态 + **归零请离单人（含房主自动转移）、房间继续等待（S-19 / C-14 / D-03）** + 空房 / PREPARING 超时由框架自然解散(6.3 / 6.3.2) + 座位卡锚定与样式矩阵(4.5.4) | ✅ | 19 项逐项核对见 6.1.2；`roomInfo` 键已按源码修正；C-07…C-14 随第 6/7 章落地；S-11…S-18 为插件待补，均以主框架能力为准 |
| PVE 人机 | `0x1050/1052/104C` + `createPveSessionWithConfig/leavePveSession`；**S-16 / C-13** 扩 `PveCreateReq` 包类 / 禁将 / 点将字段 | 大厅「人机对战」页签「开始对战」(7.1.1) → **`MatchPage` 的 `pve` 匹配画面**(7.1.3) → `GamePage`（选将为页内 `HeroPickDialog`）→ 结算再来一局；「对战设置」→ **`PveSetupDialog`**(7.1.2) | ✅ | **无等待页 / 无房间概念 / AI 自动入局**；积分任何场次不暴露 |
| 选将 / 开局 | `GameStartPush` → 主公 `ASK_HERO_PICK`(17) → 其余同时 → `EVT_GAME_START`(21) | 匹配动画 → `GamePage` → `HeroPickDialog`(4.5.8，不压暗桌面) → 开局揭晓动画(10.3.1) | ✅ | 身份由 Ask 字段 14 提前带入对话框；零新增消息号 |
| **询问面板（19 个 AskType）** | `YES_NO`(0) … `TRUSTEE_CONFIRM`(18)，含预留 7/12/14/15/16/18 | **面板工厂**：`qml/ask/ask_answer.js`（唯一映射表 + 唯一 payload 构造）+ 13 个面板 QML + `AskPanelFactory.qml`（`Loader` 分派，QML 内零 type 数值分支）+ `AskOverlay.qml`（只做宿主）+ `GenericAskPanel` 兜底 | ✅ | `RESPOND_SHAN_DUAL`(7) / `RESPOND_GIVE`(12) / `USE_SKILL`(14) / 拼点(15) / `JUDGE_REPLACE`(16) / `TRUSTEE_CONFIRM`(18) 六型服务端零产生点（见 9.2 表实测列），面板已预留；判据 L1 47 / L2 26 见 `S10_ch9_测试与验收.md` |
| **Ask 状态广播 / 他人倒计时（D-01）** | ✅ `issue_ask()` 保留私有 `AskPush` 单播 + 新增 `deliver_public` 的 `AskStatePush`(0x1114) 脱敏广播（仅 field1..7），协议 `1.2` | 8.2.4 `SeatTurnStrip` + `askState` 属性（第 8 章切绑定后精确同步 + 显秒数） | ✅ **服务端缺陷已关闭** | 2.7 C-06 / 14.7 S-9；V2-24 / V2-25 已第 2 章收口，V14-5 改为收口复核 |
| 选牌交互（暗牌/明牌） | `trick.cpp:163-185` 过河拆桥二次 `ASK_CHOOSE_CARD`，`option_cards` 含手牌+判定区+装备区 | `AskCardPanel` 手牌显牌背+序号、装备/判定区显明牌（10.3.6） | ✅ | 依赖 `options[].card`（基线 `onAsk` 已解析） |
| **对局事件（21 个 EVT_*）** | 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21 | 10.3.1 流程→界面映射表 + 3.7 动画矩阵 + 8.11 核对表 47 项 + `FxRegistry` | ✅ **21 个事件码已全放行**（C-01），18 个 `msg_id` 全登记（C-02/C-05） | 第 2 章已补齐 6 个 `case` 并移除 case 20 的 `round_start` 过滤；`MockGameClient` 同步 1..21 码假事件；L1 静态验收 V2-20 / V2-21 全绿 |
| 处理区牌位 / 弃牌堆 | `CardArea::PROCESSING=2`、`engine.cpp:481` 入区、`:507` `flush_processing` | `StageModel` 五态(10.3.5) | ✅ | 纯 QML 本地态，零 C++/零协议；精确 `from/to` 走 C-03 可选增强 |
| 牌堆统计 | `round_start` 轮次有；总量无字段 | 8.11.9 信息条「第 N 轮」+ `—` | ✅（分层） | S-4 补字段后只换一个绑定 |
| 动画 / 音频 / 主题 | 事件流 + `EVT_SKILL_FIRE` | 3.7 零资源动画 / 3.9 配音 49 插入点 / 3.8.7 单 JSON 主题 | ✅ | 全部 `fx.*` 令牌、资源缺失兜底（A.5.1） |
| 聊天 / 公告 / 横幅 / 排行 / 资料 | `0x1020/1022/1023/1060/1062/1000/1002/1004` + 框架聊天 | 5.5 两框 + tab / 5.4 公告 / 6.4 排行 / 5.3 个人中心 / 顶部滚动横幅（0x1023） | ✅ | 战报走 10.2 方案 B |
| 托管 / 断线 / 逃跑 / 结算 / 回放 | `0x1204` / `flee_deadline_ms` / `RoomTimerPush.kind=offline` / `GameOverPush` / `ReplayPage` / 录像 `state_fp` | 8.8 托管、8.11 #42 与 6.3.2 掉线宽限、11.1 结算、12.1 回放 | ✅ | #42 宽限剩余秒数由 S-14 广播下发（第 6 章已达标），`trustee/online` + Toast 临时降级已取消 |
| 桌面 / 移动自适应 | Qt 5.15.2 + QML + 纯 C++ 业务层 | 4.5.5 四区比例 + 11.4 断点 / 11.4.2 移动端 7 项障碍 | ✅（桌面）/ ⚠️（移动工程未就绪） | 本期先桌面验证；`main.cpp` 高 DPI 属性已落地并通过 V3-22 四档实测 |
| 竞场 / 观星专用面板 / 旁观 / 普通场高级参数 | 服务端延后或**插件尚待补齐、主框架管道具备**（旁观 **S-11**、`0x1040` 包清单 **S-12**、普通场配置执行 **S-15**、白名单下发 **S-17**、换座 **S-18**；**S-13 / S-16 已分别在第 6/7 章落地**） | 首页竞技场卡 → **`MatchPage` 的 `comingSoon` 漂亮占位**（7.2）/ `GenericAskPanel` / 旁观禁用态 + 配置面板按真实能力可改 `allow_spectate` / 用将用牌徽标只读且标「由服务器统一设置」/ 建房参数经 C-11 落地 / 倒计时由 `RoomTimerEvt` 驱动（第 6 章已达标）/ **普通场与积分零用户入口** | ✅ | 明确登记为「不做假入口」（6.1.2 #15/#16/#18、6.1.0、6.2、7.2、14.7）；补齐后只换绑定、启用按钮或停用补发，页面零改动，**服务端主框架零修改** |

**覆盖结论**：页面链、普通场大厅六类入口（房间列表 / 旁观 / 快速加入 / 建房 / 指定房间加入 / 加密房）、建房参数（房间名 / 人数 / 出牌时长 / 允许聊天 / 允许旁观 / 密码）、等待页（房间信息 / 用将用牌 / 准备态 / 同 IP / 聊天 / 座位卡 / 玩家资料 / 未准备倒计时 / 踢人 / 防占座单步直出）、对局页他人武将 hover 详情（8.2.5）、**`MatchPage` 匹配 AI 与竞技场占位画面（7.1.3 / 7.2）**、**PVE 用户设置入口（7.1.2）**、19 个 Ask 面板、20 条 handler、21 个事件码、11 类 `0x1048` 房间事件、5 条 `debug_tools` 消息、3 类 `0x104C` PVE 事件、PVE/普通场/选将/结算/回放流程均有对应 UI 落位，无整段流程缺页面；C-07…C-14 为纯客户端契约补齐；**S-13 / S-16 已分别在第 6/7 章落地，S-12 的 `0x1042` 包清单已落地**（`0x1040` 的 `modeInfo` 仍待补，首页「将池」已标注走本地规则基线）；剩余 S-11 / S-15 / S-17 / S-18 为插件待补（全部落在主框架既有能力内，框架零修改），补齐前均有明确临时降级或不做假入口。**D-01（他人出牌倒计时广播，14.7 S-9）已于第 2 章关闭**（`AskStatePush` / 协议 `1.2` / 双端 `askState` 契约），V14-5 改为收口复核；**D-02 / D-03（等待房倒计时广播与归零请离，14.7 S-14 / S-19）已于第 6 章合流并切达标态**（V6-24 / V6-28 全绿，6.3.2 临时降级已取消），V14-7 / V14-8 改判第 14 章收口复核，不允许以降级态交付。基线 `decode_event` 仅解码 15 个事件码（C-01/C-02）的问题已在第 2 章补齐到 21 码，`MockGameClient` 同步等价假事件，第 4 章 Mock 联调不再有事件源缺口。

★**契约信号落位**：`skillTriggered(skillId)` → 8.10 技能展示区高亮与 10.3.4 技能动画辅助；`gameDataReadyChanged` → 3.5 数据加载状态与 V2-7；`roomListReceived` → 6.1 房间浮层全量列表。三者均为基线已落地信号，QML 直接绑定，无新增契约。

### 14.9 交付前置动作与收口验收

本章列出交付前置动作与收口验收判据。客户端源码目录 / 编译 / 安装 / 运行时布局以总体方案书 2.6.4 / 2.6.1 / 2.6.5 为唯一权威，本文 1.4 引用不重复定义；章节间矛盾的修正一律在对应章节就地完成。

**A. 前置动作（7 项，按优先级）**

> ★**状态口径**：**#1 / #2 / #4 已在第 2 章完成**（C-01…C-06 与 D-01），**#3 已在第 3/4 章完成**，**#5 / #6 已随第 6 章房间链合流**（S-14 / D-02 的 `RoomTimerEvt` 广播、S-19 / D-03 的归零请离达标态均已实现并自动化验收，见 `examples/sanguosha_client/docs/S10_ch6_测试与验收.md` 的 V6-24 / V6-28 与 M6-7 / M6-8），**#7 的 Release 构建与安装已按总体方案书 2.6.1 完成**。七项均不再列为交付前待办；保留编号与依据便于追溯。V14-5 / V14-7 / V14-8 因此改判「收口复核」，证据在第 14 章归档。

| # | 动作 | 归属 | 不做会怎样 | 工期量级 |
|---|---|---|---|---|
| 1 | ✅ **第 2 章已完成｜C-01/C-02/C-03/C-05**：`decode_event` 补 6 个 `case` → 21 码全放行、case 20 全放行 `msg_id`、`em` 增 `msgId/args/targets/costs/cards/fromArea/toArea`；`i18n.js` 四张表（含独立 `msgIdMap` 18 键）；`MockGameClient` 同步 1..21 码假事件 | `modules/game`（纯客户端，零协议改动） | —（缺口已消除；L1 静态验收 V2-20 / V2-21 / V2-22 / V2-18 全绿） | 小（1 个函数 + 1 张表） |
| 2 | ✅ **第 2 章已完成｜C-04**：解析 `GameStartPush` field 8/11 → `askTimeMsDefault` 属性（双实现缺省 15000） | 同上 | —（缺口已消除；V2-23 全绿） | 极小 |
| 3 | ✅ **第 3/4 章已完成｜**第 3 章设计系统 + 第 4 章骨架（`main.qml` 状态机（含 `heroPicking` / `matching` 本地态）、`StackView`、15 页占位（含 `MatchPage`）、两个 qrc、`SgsTheme`/`SgsArtProvider`/`SgsAudioProvider` 单例、`main.cpp` 高 DPI 属性） | `apps/sgs_qt` | —（缺口已消除；15 页可路由、Mock 两条全链路联调通过，见 V4-1…V4-29） | 第 3/4 章 |
| 4 | ✅ **第 2 章已完成｜C-06 / D-01**：服务端 `AskStatePush`(0x1114) 脱敏广播（仅 field1..7）+ 协议 MINOR `1.2`；客户端 `askState` 属性 / `askStateReceived` 信号 + Mock 假推送与清条 | 服务端插件 + `modules/game`（主框架零改动） | —（D-01 缺陷已关闭；V2-24 / V2-25 全绿、无头回归 `state_fp` 零漂移） | 中（1 条推送 + 1 个编解码 + 1 个属性，主框架已支持广播） |
| 5 | ✅ **第 6 章已完成｜S-14 / D-02（并行轨道）**：插件在 `room_on_tick()` 推 `RoomTimerEvt`（房间层走 `push_room_event()` → `broadcastRoom()`，与 session 内 `deliver_public()` 底层同源；主框架 `broadcastRoom` / `startTimer` 已具备，**零框架改动**）；客户端 C-12 解码 + Mock 同步 | 服务端插件 + `modules/game` | —（缺口已消除；V6-24 全绿、M6-7 双端倒计时同步自动化通过，6.3.2 已切达标态） | 中（1 条推送 + 1 个解码），第 6 章已合流 |
| 6 | ✅ **第 6 章已完成｜S-19 / D-03（并行轨道）**：删除插件 `step_degrade()` stage 2 的主动 `dismissRoom` 分支；到期广播 `RoomTimerEvt(action=auto_kick)` + `AskLeave(8,auto=true)` → 目标自动 `leaveRoom()`（房主场景由框架 `transfer_ownership` 自动转移、`OwnerChanged(evt=7)` 广播），不响应时房主 `KickSuggest(auto=true)` 自动回 `0x104E`（**主框架能力已具备、零修改**）；客户端 **C-14** 解码 + 自动离场 + OwnerChanged 刷新 + Mock 同步 | 服务端插件 + `modules/game` | —（缺口已消除；V6-28 全绿、M6-8 普通玩家 / 房主 / 离线三态自动化通过，插件主动 `dismissRoom` 调用 0） | 中（删一段 + 1 个 action 位 + 1 个自动离场应答），第 6 章已合流、V14-8 改判收口复核 |
| 7 | ✅ **第 4 章已完成｜构建 / 安装 / 运行时目录约定**：按总体方案书 **2.6.1 阶段五** 完成一次 Release 构建与安装（命令与标准路径只在总体方案书定义）；核对 `CMakeLists.txt` 零写死路径、`install()` 全相对 `DESTINATION`、运行时布局（安装落盘清单 / 运行时生成清单、源码唯一源、只读划分，含 `config/servers.json` 与 `config/mode_ui.json` 两个只读副本）与 `data/` / 资源文件清单符合 **2.6.5** | `apps/sgs_qt` / 构建脚本 | —（已核对：安装根目录 `bin/` `config/` `share/sanguosha/` 落盘齐全，V4-29 静态判据全绿） | 极小（1 条命令 + 静态检查） |

★**C-03**（多目标 / `costs[]` / `from/to/cards`）为 P1 展示层增强，UI 已给降级，不阻塞客户端主轨；★**构建/安装路径由命令行指定**（总体方案书 2.6.1），任何 `CMakeLists.txt` 内硬编码 `build-release` / `install-release` 路径一律判 FAIL（V4-29）；**C-06 / D-01 与 S-14 / D-02 均不是可选项**——二者同属「官方标准要求全场可见倒计时、主框架 `broadcastRoom` 已支持、插件补推送」的必达缺陷修复（1.3.1），**服务端主框架零修改**；✅ **D-01 已在第 2 章关闭**，V14-5 改为收口复核；✅ **S-14 / D-02 与 S-19 / D-03 均已在第 6 章合流并切到达标态**（V6-24 / V6-28 全绿，M6-7 / M6-8 自动化通过，6.3.2 临时降级已取消），V14-7 / V14-8 改判第 14 章收口复核，不允许以降级态交付。

**B. 收口验收**

| 编号 | 验收项 | 通过判据 | 自动/人工 |
|---|---|---|---|
| V14-1 | 覆盖对拍 | 14.8 落位表 **15 行**逐项核对，并以插件 `kHandlerTable` / `RoomEventCode` / `PveEventCode` 反查；`0x1048` 11 类事件（含 8/9 防占座、11 房间倒计时）、5 条 `debug_tools` 消息、20 条 handler、3 类 PVE 事件全部落位；无「服务端有能力但 UI 无入口」、无「UI 有入口但主框架 / 插件均未实现」的假按钮 | 自动+人工 |
| V14-2 | 事件源 | ✅ **V2-1…V2-25 契约侧/自动项已在第 2 章全绿**（界面实调按 S10_ch2 文档 3.2 顺延，不冒充已验）：21 码全放行、18 个 `msg_id` 全登记、脱敏白名单、双端契约零差异、协议 `1.2` 与旧录像回放 `state_fp` 零漂移；`MockGameClient` 等价假事件贯穿 Mock 验证（含濒死/判定/五谷/AOE/技能/他人 Ask 广播）；真机实调留 V8-45 | 自动 |
| V14-3 | 章节一致性 | 全篇表格零错列、无悬空引用、无「原方案/现改为」对照痕迹、无相互矛盾的口径，且**不设置矛盾 / 决策 / 审查汇总表**（矛盾一律在对应章节就地修正）；全篇无评审、修订、答疑类过程叙述；两份方案书的目录 / 编译 / 安装 / 视觉约束无重复定义、无冲突；全篇无待确认项、无修订过程痕迹 | 自动+审查 |
| V14-4 | 桌面可跑 | `QT_QPA_PLATFORM=minimal` 启动 → 15 页可路由 → Mock 走完「选服→登录→首页→身份局→建房→准备→开局→选将→对局→结算→回放」与「首页→人机对战→匹配 AI→选将→对局→结算」两条全链路，无白屏、无崩溃 | 自动+人工 |
| V14-5 | **官方标准收口复核（D-01 已于第 2 章关闭）** | 复核第 2 章收口证据：`AskStatePush`(0x1114) 广播落地、双端契约与 Mock 同步、协议 `1.2`、三版本校验、V2-24 / V2-25 全绿；再核第 8 章 V8-45 / V8-46 真机实调：8 人局他人出牌倒计时全场精确同步且显秒数，广播不含任何私有选项 / 牌 / 候选武将。**真机实调未过则整份交付判 FAIL** | 自动+人工 |
| V14-6 | **逐章门禁齐全** | 1.5.1 表 **13 行**每章均有推进步骤、`VN-x` 判据、L1/L2/L3 测试方式与确认门禁；14.10 的章节确认记录逐章签字齐全；无跳章、无未测试章节、无带病推进；第 3/4 章已按总体方案书 2.6.1 完成 Release 构建与安装、运行时布局符合 2.6.5 | 自动+审查 |
| V14-7 | **官方标准达标（D-02 关闭）** | `RoomTimerPush` 经 `deliver_public` 全体广播、200ms ticker 节流、双端契约与 Mock 同步、三版本校验通过；V6-24 全绿；两客户端同观一未准备座位，倒计时同步收缩且显「N s」，`kind=owner/offline` 与清条动作正确；抓包确认**服务端主框架零修改**；6.3.2 临时参考态已取消。**未关闭则整份交付判 FAIL** | 自动+人工 |
| V14-8 | **官方标准达标（D-03 关闭）** | 8 人房 7 人已准备、1 人未准备，倒计时归零；未准备者为普通玩家 / 房主 / 离线 三种；抓包核对 `dismissRoom` 调用：`action=auto_kick` 广播 + 目标客户端自动 `leaveRoom()`（主路径）/ 房主 `0x104E`（兜底），目标单人离场、座位恢复空位、**其余座位与房间状态不变**、房间保持 PREPARING；房主场景 `OwnerChanged(evt=7)` 后下一人自动接任房主；**插件主动 `dismissRoom` 调用次数 0**、`src/**` 零修改、`auto` 幂等；解散只由框架 `now_empty`（立即）或 `prepare_timeout_minutes`（5 分钟）自然触发；V6-28 全绿；6.3.2 主动解散分支已删除。**未关闭则整份交付判 FAIL** | 自动+人工 |

---

### 14.10 章节确认记录与门禁执行规则（★每完成一章，测试并确认）

**1. 门禁定义**

一章「完成」= 以下 7 项同时满足，缺一不可：

| # | 条件 | 判据来源 |
|---|---|---|
| 1 | 1.5.1 该章「推进步骤」全部按序做完，无跳步 | 1.5.1 |
| 2 | 本章全部 `VN-x` **自动项脚本全绿** | 各章验收步骤表 |
| 3 | 本章全部 **人工项逐条登记结论**（渲染 / 手感 / 布局 / 观感） | 14.1 L3 + 各章末列 |
| 4 | L1 静态检查 + L2 黑盒自动化 + L3 人工审查三层通过 | 14.1 / 14.2 / 14.3 |
| 5 | `MockGameClient` 与真实 `GameClient` **双跑本章链路**，V4-4 契约差异为 0 | 4.2 / 14.1 |
| 6 | `git status` 工作区仅本章改动、无临时文件 / 日志 / 构建产物落源码目录 | 14.5 |
| 7 | **用户 / 负责人确认签字**，记录填入下表 | 本节第 2 条 |

★**未过门禁**：留在本章修复 → 重跑本章全部 `VN-x`（不是只补失败项）→ 重新确认；**禁止**把未完成项、未测项、失败项带到下一章。下一章开工前须复核上一章门禁记录为「通过」。

**2. 章节确认记录模板（每章一份，落 `examples/sanguosha_cpp_plugin/docs/S10_章节确认记录.md`，按总体方案书「三国杀业务文档归属」约定；不进 `apps/`、`modules/`、`libs/`、`sgs_core/` 等代码目录）**

| 字段 | 填写内容 |
|---|---|
| 章 / 主题 | 如「第 8 章 · 对局主界面」 |
| 完成日期 | `YYYY-MM-DD` |
| 推进步骤 | 逐条勾选 1.5.1 对应行的步骤编号 |
| 自动项结果 | 本章 `VN-x` 自动项清单 + 脚本输出（PASS/FAIL + 日志路径） |
| 人工项结论 | 逐条写「验收项 → 结论（通过 / 不通过 + 现象）」，L3 清单 14.6 同步勾 |
| Mock / 真实双跑 | 两条链路的起止页面 / 局数 / `state_fp` 对拍结果 |
| 契约一致性 | V4-4 差异数（必须为 0） |
| git 状态 | `git status --short` 摘要（仅本章改动） |
| 遗留项 | 无 / 若有则写编号、归属章节、是否阻塞下一章（**阻塞项一律不得带入**） |
| 确认人 / 结论 | 用户或负责人签字；结论「通过，解锁第 N+1 章」或「不通过，留本章修复」 |

**3. 并行轨道的门禁**

C-06 / D-01 与 S-14 / D-02 两条服务端补丁均不占客户端章序，且**服务端主框架零修改**：① ✅ **D-01 已于第 2 章关闭**，`AskStatePush`(0x1114) 与双端 `askState` 契约已可用，8.2.4 在第 8 章只需切换绑定到达标态；② 第 6 章房间页验收前 `RoomTimerPush` 必须可用，6.3.2 才能从临时参考态切到达标态；③ 第 14 章 V14-5 改为收口复核、V14-7 必须关闭，任一未过整份交付 FAIL。并行轨道自身的确认记录同样按上表填写，归属标「服务端并行轨 · S-9 / S-14」，其中 S-9 的确认记录须引用第 2 章 `S10_ch2_测试与验收.md` 的实测结论。

**4. 返工与变更纪律**

- 任一后续章节发现前序章节的契约 / 几何 / 色值缺陷，按 2.4「只增不改」修前序章节，**并重新跑该前序章节的门禁**（不是只改文档）。
- 主题配色、比例常量、资源路径、音频 id 一律回第 3 章改主题包 / 单例，不得在后续章节另写（1.5 说明段）。
- 每章门禁记录与方案书版本号同批归档；方案书升版时，已通过章节的 `VN-x` 编号不得重排，只追加。

**5. 循序渐进总检表（交付前逐章打勾）**

`✅ 第2章` → `✅ 第3章` → `✅ 第4章（阶段A收口）` → `✅ 第5章` → `✅ 第6章` → `✅ 第7章（PVE 设置 / 匹配画面 / 竞技场占位）` → `✅ 第8章（askState 达标态 / V8-45·46）` → `✅ 第9章` → `✅ 第10章` → `✅ 第11章` → `✅ 第12章` → `✅ 第13章` → `⬜ 第14章（技术侧收口：L1 78/0、L2 19/0、真机 14/0；M14-9…11 双桌面 GUI 项 BLOCKED，待补跑 + 用户签字）` → `⬜ 交付`

---



## 附录 A　UI 可依赖的契约速查

### A.1 `GameClient` 属性（`Q_PROPERTY`）

连接/账号：`connected` `loggedIn` `myNickname` `myScore`
大厅/房间：`roomList` `roomId` `sessionId` `roomInfo` `inRoom` `players` `allReady` `isOwner` `playerCount`
匹配：`inMatch` `matchWaitSec`
对局：`inGame` `mySeat` `selfSeatInfo` `handCards` `currentAsk` `turnSeat` `phaseId` **`askState`**（C-06 / D-01，服务端权威 Ask 状态广播）
其它：`leaderboard` `announcements` `chatMessages` `recordEnabled`

**★选将期（2.2）**：**无新增属性 / 信号 / 协议字段**。`currentAsk` 现有键（`type/seq/seat/actor/prompt/options/min_choose/max_choose/target_min/target_max/depth/timeout_ms/hero_candidates`）足以承载 `HeroPickPage`；QML 本地 `heroPicking` 由 `type===17` 推导，座位人数取 `roomInfo.seat_count`（普通场）或 `createPveSession` 的本地配置对象（PVE，7.1.2）；`matching` 同为 QML 本地态（4.3 / 7.1.3），不进协议、不写 `GameClient`。`GameStartPush` 的先后时序见 2.2 源码表。
**★2.7 补充项对应的契约增量（按 2.4 只增不改 + Mock 同步）**：C-04 → `Q_PROPERTY(quint32 askTimeMsDefault)`（解析 `GameStartPush` field 8/11 已有字段，零协议改动）；**C-06 / D-01 → `Q_PROPERTY(QVariantMap askState)` + `askStateReceived(QVariant)` 信号 + `AskStatePush`(建议 0x1114) 脱敏广播 + 协议 MINOR + Mock 同步**；C-02/C-03 → `eventPushed(em)` 增加 `msgId/args/from/to/cards/targets/costs` 键（不新增 `Q_PROPERTY`/信号）；C-01 → 仅 `decode_event` 增 6 个 `case`；C-06 → 若做则需服务端广播 + 协议 MINOR（P3）。以上均不影响既有属性/信号/方法签名。

### A.2 `GameClient` 信号（UI 主要订阅）

`connectedChanged(bool)` `loggedInChanged(bool)` `selfInfoUpdated` `roomListUpdated` `roomInfoUpdated` `roomStateChanged` `playersUpdated` `roomEvent(int)` `roomDismissed()` `pveSessionStarted()` `pveSessionEnded()` `ownerChanged(int,bool)` `matchStateChanged` `gameStateChanged` `selfSeatUpdated` `handCardsUpdated` `askReceived(QVariant)` `turnChanged(int)` `phaseChanged(int)` `eventPushed(QVariant)` `gameOver(QVariant)` `leaderboardUpdated` `announcementsUpdated` `chatReceived` `recordEnabledChanged` `errorOccurred(int,QString)` `versionMismatch(...)` `askConsistencyWarning` `snapshotFpMismatched` `gameLogReceived(quint64,QString)` `announcementChanged(quint32,int)` `leaderboardRefreshed(QVariantMap)` `trusteeChanged(...)` `nicknameCreated/profileReceived/nicknameChanged/announcementListReceived/modeInfoReceived/roomQueried/roomConfigUpdated/playerKicked/debugGameEnded/devPongReceived/leaderboardReceived/arenaNotify`
**本文新增**：`askTimedOut(quint64)`（G-03）、`askStateReceived(QVariant)`（C-06 / D-01）

### A.3 `GameClient` 可调用（`Q_INVOKABLE`）

连接：`connectToServer` `login` `logout` `loginOrRegister` `registerAccount`
房间：`refreshRoomList` `queryRoom` `createRoom` `joinRoom` `quickJoin` `leaveRoom` `setReady` `kickPlayer(int)` `updateRoomConfig(QVariantMap)` `startGame`
匹配：`startMatch` `cancelMatch`
其它：`refreshLeaderboard` `refreshAnnouncements` `sendChat` `answerAsk` `requestToggleTrustee` `queryLegalCards` `queryLegalTargets` `isCardPlayable` `createNickname` `changeNickname` `queryProfile`
**本文新增 `Q_INVOKABLE`**：`getModeInfo` `createPveSession` `leavePveSession` `debugEndGame` `devPing`（G-08）
**本文新增 `Q_INVOKABLE`（查表类，只读 hero_db/skill_db）**：`heroInfo(heroId)` `heroSkills(heroId)`（G-12，见 8.10）
**本文新增 `Q_INVOKABLE`（只读查询，G-16/G-17）**：`distanceTo(fromSeat,toSeat)` `attackRangeOf(seat)` `handLimitOf(seat)`
**本文新增 `Q_PROPERTY`**：`lordSeat`（G-18）

### A.3.1 只读查表方法的返回结构（G-12）

```
heroInfo(id)   → { id, name, kingdom, kingdomName, male, maxHp, lord }
heroSkills(id) → [ { id, name, locked, lord, desc, kind } ]    // kind: locked|triggered|active|zhugong
```
★二者**只查 `hero_db` / `skill_db`，不调 `Engine`、不做合法性推演**；未加载数据时返回空（不崩溃）。

### A.4 模型字段

- `PlayerListModel`（`players`）：`seat playerId nickname heroId heroName kingdom kingdomName hp maxHp handCount role roleName roleRevealed alive fled trustee online chained flipped equips armor isSelf isOwner isLord ready isAi` + **新增** `judgeArea` `equipSlots`
- `selfSeatInfo`（本人）：上表同构字段 + `handCount` + **新增（G-11）** `marks` `grantedSkills`
- `HandCardsModel`（`handCards`）新增字段：`range`（G-14，仅武器有效）

### A.5 资源白名单与兜底矩阵（3.6 / 3.9，静态检查可枚举）
★**运行时落位引用**：本附录的 `resources/...` 是**源码树内配置、资源及运行所需分发文件的唯一核心源**（服务器列表为唯一例外：源码出厂 1 条本地默认服务器，用户增改删只写用户态、不回写源码）；安装时以只读部署副本落到安装根 `config/`（含 `servers.json` 与 `mode_ui.json` 两个只读副本）与 `share/sanguosha/`（含 `data/` 规则 JSON、主题、位图、音频、字体），**禁止直接编辑、程序不得写入**；运行时由程序生成的只有 `logs/`、`replays/` 与用户态 `servers.json`。完整清单、路径解析与查找优先级一律见总体方案书 **2.6.5**，本文不重述；qrc 内嵌为只读兜底。

```
# 位图（只允许 2 类，约束② 红线）
resources/images/heroes/<pack>/<base>__<pack>.png   # ① 武将图   目标 3:4
resources/images/cards/<pack>/<code>.png             # ② 手牌图   目标 62:87
# ★牌背已改自绘（CardBack.qml），无图片；占位图一律自绘，不入库

# 音频（用户资源，可整体缺失）
resources/audio/bgm/<id>.ogg
resources/audio/sfx/<id>.ogg
resources/audio/voice/<heroId>/<clipId>_<nn>.ogg
resources/audio/subtitles.json                       # 可选字幕

# 主题包 / 字体（用户资源，可整体缺失）
resources/theme/<name>.json                          # default.json 为程序自带
resources/fonts/*                                    # 可选
```
**除此之外，仓库内不得出现任何位图、矢量图或非白名单资源文件。**

#### A.5.1 用户资源清单与软件兜底矩阵（★缺任一资源均可运行）

| # | 资源类 | 用户提供内容 | 路径 / 命名 | 推荐规格 | **程序兜底（用户不提供时）** | 验收 |
|---|---|---|---|---|---|---|
| 1 | 武将图 | 每位武将一张立绘 | `images/heroes/<pack>/<base>__<pack>.png` | 900×1200 / 3:4 | `HeroSilhouette.qml`：**浅色背景 + 正中暗黑人形剪影** + 武将名/势力字，同尺寸 | V3-13 |
| 2 | 卡牌图 | 每 `code` 一张（杀、闪、桃…） | `images/cards/<pack>/<code>.png` | 620×870 / 62:87 | `CardFrame.qml：**官方卡牌背景**（羊皮纸+金边+回纹）+ **牌名居中靠上** + 花色点数，同尺寸 | V3-13 |
| 3 | 比例不符的图 | 任意宽高比 | 同上 | — | 3.4 居中裁剪（武将焦点 0.30 / 卡牌 0.50）→ 等比缩放；不拉伸、不留边 | V3-14 |
| 4 | BGM | 大厅 / 房间 / 对局 / 胜负音乐 | `audio/bgm/<id>.ogg` | 44.1kHz 循环 | 静默（界面与对局完全正常） | V3-12 |
| 5 | UI / 出牌 / 流程音效 | 按钮、杀/闪/桃、摸弃牌、判定、伤害、濒死、阵亡、技能等 | `audio/sfx/<id>.ogg` | ≤1.5s 单声道 | `SgsAudioFallback` **程序合成 PCM**（按类别不同基频/时长/包络），零文件依赖 | V3-12 / V10-14 |
| 6 | 武将台词 | 技能 / 阵亡 / 胜利 / 登场四类语音 | `audio/voice/<heroId>/<clipId>_<nn>.ogg` | ≤4s 单声道，可多条随机 | 「中文文字字幕 + 短提示音」，**不伪造人声**；字幕取 `subtitles.json` 或 `i18n.js` | V3-12 / V10-14 |
| 7 | 台词字幕 | 可选文本 | `audio/subtitles.json` | UTF-8 JSON | 不显示字幕；流程不受影响 | V3-12 |
| 8 | 主题包 | 自定义配色 | `theme/<name>.json` | 语义令牌全集 | 逐令牌回落内置 `default.json` | V3-10 |
| 9 | 字体 | 中文正文字体 | `fonts/*` | TTF/OTF | 系统字体回落 | V11-6 |
| 10 | 外部目录整体 | `SGS_ART_DIR` | 与 `resources/` 同构 | — | 逐项回落内嵌资源 → 程序兜底 | V3-7 |

> ★**总纪律**：① 兜底只在 `SgsArtProvider` / `SgsAudioProvider` / `SgsTheme` 三层 provider 内完成，QML 不写资源存在性分支；② 兜底产物与真实资源**同尺寸、同语义、同交互**，后期补资源只放文件、不改代码；③ 任何资源缺失都不得改变布局几何、不得崩溃 / 白屏 / 报错弹框；④ 静态检查可枚举上表全部路径模式。

- `HandCardsModel`（`handCards`）：`cardId rawId suit suitName rank rankName type typeName name nameCn code playable groupId`
- `ChatListModel`（`chatMessages`）：`channel senderId senderName message timestamp timeText kind system`
- `VariantListModel`（`roomList` / `leaderboard`）：`model.item.<字段>`；房间条目 `room_id category current_players max_players state encrypted locked label`；榜单条目 `rank player_id nickname score`

### A.6 对局界面布局依赖的契约（基线 `dev a4c09e5`）

| # | 布局需要 | 当前源码 | 结论 / 降级 |
|---|---|---|---|
| 1 | 四区几何输入 | `ApplicationWindow` 的 `W/H`；`roomInfo.seat_count/mode_id/play_time_sec/allow_chat` | ✅ 直接用 |
| 2 | 座位数据 | `players`（`seat/nickname/heroId/heroName/kingdom/kingdomName/hp/maxHp/handCount/role/roleName/roleRevealed/alive/fled/trustee/online/chained/flipped/equipSlots/judgeArea/armor/isLord/isSelf`）、`mySeat`、`lordSeat`、`turnSeat`、`phaseId` | ✅ 第 2 章已落地（G-04/05/06/18 + 附录 A.4） |
| 3 | 技能 / 描述 | `heroInfo()` / `heroSkills()` / `cardDesc()` | ✅ 已落地（G-12/G-13） |
| 4 | 手牌与合法性 | `handCards`、`queryLegalCards()`、`queryLegalTargets()`、`isCardPlayable()`、`playable` | ✅ 已落地 |
| 5 | 手牌上限「当前/上限」 | `handLimitOf(seat)` | ✅ 已落地（G-17），**用权威值，不用推导值** |
| 6 | 距离 / 攻击范围 | `distanceTo()` / `attackRangeOf()` | ✅ 已落地（G-16），与 `queryLegalTargets()` 一致性由 V8-14 保证 |
| 7 | 轮次「第 N 轮」 | `eventPushed(evt)` 的 `evt.evt===20`（`MessageEvt{msg_id="round_start"}`），`evt.value = round_no`；`GameClient::decode_event` case 20 已落地 | ⚠️ **无 `Q_PROPERTY roundNo`**：本期由 `GameInfoBar` 订阅事件维护展示值；登记 **A-02**（建议补只读属性，纯展示、不写 `state_`） |
| 8 | 牌堆 / 弃牌堆剩余 | ❌ 协议全链路无字段（8.11.9） | ❌ **显示 `—`**，禁止造假；10.3.1 同口径 |
| 9 | 身份构成条 | 总体方案书 7.5 / 插件 `config/sanguosha_rooms.json::identity_table`；客户端 `sgs_core/data/` 无此文件 | ⚠️ 本期用 `qml/js/identity_table.js` 展示镜像表 + CI 差集检查；登记 **A-03**（建议补 `identityTableOf(seatCount)` 只读查询，随 `sgs_load_game_data` 加载） |
| 10 | 公告滚动横幅 | `announcements`、`announcementChanged(revision, enabledCount)`、`refreshAnnouncements()` | ✅ 已落地（5.4） |
| 11 | 聊天频道 | 框架 `kWorldChannelId="__world__"`、`kRoomChannelPrefix="room:"`、`kDmChannelPrefix="dm:"`（黑盒 C-01/02/03 验证）；`chatMessages`、`sendChat()` | ✅ **C-01 已修复**：`sendChat()` 空 channel 回落权威串（`toPlayer!=0` → `dm:<lo>:<hi>` 升序，否则 `__world__`；Mock 同口径）；UI 仍显式传频道串；私聊本期不做 tab |
| 12 | 托管 | `requestToggleTrustee(bool)`、`trusteeChanged`、`players[].trustee` | ✅ 已落地（G-08） |
| 13 | 返回 = 逃跑 | `leaveRoom()` / `leavePveSession()`；总体方案书 8.10「存活玩家 PLAYING 期 LeaveRoom → `fled=true` 立即判逃跑」，阵亡放行 | ✅ 已落地；UI 必须二次确认 + 按 `alive` 分支文案 |
| 14 | 主题 / 皮肤切换 | `SGS_ART_DIR` 启动期读取、`SgsArtProvider` 查找优先级（3.4 / F-50） | ✅ **主题包即时生效已落地**（`SgsTheme.loadTheme()` + `themeRevision` + `Image.cache:false`，3.8.7 / 11.3）；登记项 A-01 已关闭。★切换主题不重建对局、不重发任何协议；外部图片目录仍在启动期读取，运行中新增图片由 provider 按需重查 |
| 15 | 身份标记下拉框 | 无服务端字段 | ✅ **纯本地 UI 状态**（8.2.1 红线），不新增契约 |
| 16 | 对局页聊天形态 | 5.5 | ✅ 右侧常驻两框（出牌记录 + 聊天 tab），不设底部折叠抽屉 |

> 以上 A-02 / A-03 为**登记项**（C-01 已于第 5 章修复关闭）：UI 按上表降级口径开发，后续补齐时走「契约只增不改 + `GameClient`/`MockGameClient` 同 PR 同步 + 附录 A 同步更新」纪律（2.4）。

---

## 附录 B　事件码与 `evt` 字段

`eventPushed(evt)` 的键：`seq evt seat target value card skill reason`（见 `game_client.cpp::applyEvent`）。事件码表见第 10.1 节（1–21）。

## 附录 C　错误码中文文案速查

| 码 | 含义 | UI 文案建议 |
|---|---|---|
| 4 | 版本被拒 | "客户端版本过低，请升级" |
| 2015 | 房间未满 | "人数不足，无法开始" |
| 2016 | 不能踢自己 | "不能踢出自己" |
| 10001 | 配置项系统锁定 | "该配置项已锁定，不可修改" |
| 10002 | 配置值越界 | "取值超出范围（{min}–{max}）" |
| 10003 | 昵称违规 | "昵称包含违规内容"（不回显原词） |
| 10004 | 昵称已占用 | "该昵称已被使用" |
| 10005 | 昵称修改冷却中 | "昵称修改冷却中，{time} 后可再改" |
| 10006 | 已有昵称 | "已设置昵称，如需更换请使用修改" |
| 10007 | 尚无昵称 | "请先创建昵称" |
| 10009 | 查询目标不存在 | "未找到该玩家/房间" |
| 10010 | 竞技场未开放 | "竞技场当前未开放" |
| 10011 | 积分门槛不足 | "积分不足，暂不能进入竞技场" |
| 10012 | 未在队列/重复入队 | "已在匹配队列中" |
| 10020 | 开局终检失败 | "开局条件不满足（身份配比/卡包配置）" |
| 10021 | 对局操作非法 | "操作无效或已超时" |
| 10022 | 对局中不允许 | "当前状态不允许该操作" |
| 10023 | 未在对局中/已结束 | "对局已结束" |
| 10024 | 非本人座位 | "不是你的操作回合" |
| 10025 | 非 PREPARING 期 | "仅准备阶段可修改" |
| 10026 | 非法请求参数 | "参数无效" |
| 10030 | 公告请求非法 | "公告拉取失败" |

---

> **本文维护性约定**：后续任何契约变更（`GameClient`/`MockGameClient`/协议/模型字段）必须同步更新本方案书附录 A，并由第 14 章的契约一致性脚本与人工审查双重复核。

