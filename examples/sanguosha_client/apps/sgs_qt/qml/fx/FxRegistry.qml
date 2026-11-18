// qml/fx/FxRegistry.qml —— 事件码 → 处理函数 的注册表（UI 方案书 10.1 / 10.3.2 第 2 条）
//
// ★**映射表驱动**：`evt → 处理函数` 用 JS 对象注册，新增事件码只加一项；
//   未登记码**忽略且不报错**（向后兼容：服务端加新事件码不会打崩老客户端）。
// ★本文件不持有任何表现态、不画任何东西：只回答"这个码归谁处理"。
// ★为什么不做成 `switch(evt)`：10.3.2 第 2 条明文要求注册表形式，
//   否则每加一类事件都要改分派函数本体，且无法静态断言"21 个码全登记"。
import QtQuick 2.15

QtObject {
    id: root

    // 键 = 事件码字符串（Number → String，避免 QVariant 的 int/string 混键）
    // 值 = function(em) —— 处理函数是 EventFxLayer 的方法，表现态直接读写该实例（root）。
    //   ★**不要再传 host**：曾把签名写成 function(host, em) 并 `fn(host, em)`，
    //     而处理函数的第一个形参是 `em` → 每个 handler 拿到的是 host，
    //     `Number(em.seat)` 恒 NaN → 表现层"零报错但什么都不画"（本轮实测踩到）。
    //     队列、战报、音频都正常工作，只有视觉全丢，是最难看出来的一类假绿。
    property var handlers: ({})

    // 已登记的事件码数量（判据 V10-1d：必须 ≥1 且与 10.1 表一致）
    readonly property int count: {
        var n = 0;
        for (var k in root.handlers) {
            if (typeof root.handlers[k] === "function") n += 1;
        }
        return n;
    }

    // 登记一项。重复登记同一码 = 覆盖（幂等，便于组件重建后重登记）。
    function register(code, fn) {
        if (typeof fn !== "function") return;
        var n = Number(code);
        if (!(n > 0)) return;
        var m = {};
        for (var k in root.handlers) m[k] = root.handlers[k];
        m[String(n)] = fn;
        root.handlers = m;                 // ★property var 原地改不 emit，整表换新
    }

    function has(code) {
        return typeof root.handlers[String(Number(code))] === "function";
    }

    // 未登记 → 返回 false（调用方据此计 ignored，不抛错、不弹提示）
    function dispatch(code, em) {
        var fn = root.handlers[String(Number(code))];
        if (typeof fn !== "function") return false;
        fn(em);            // ★严格按 function(em) 调用（见 handlers 注释里的假绿教训）
        return true;
    }

    // 升序码表（判据用：核对 1..21 全覆盖）
    function codes() {
        var out = [];
        for (var k in root.handlers) {
            if (typeof root.handlers[k] === "function") out.push(Number(k));
        }
        out.sort(function(a, b) { return a - b; });
        return out;
    }
}
