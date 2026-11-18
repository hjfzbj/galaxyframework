#!/usr/bin/env bash
#
# tools/sync_sgs_core.sh —— sgs_core 规则库**单向**同步脚本（方案书 2.4 ④）
#
#   ★方向固定：插件侧 sgs_core/（权威源）  →  客户端侧 sgs_core/（副本）
#   ★禁止反向同步、禁止就地修改客户端副本（副本被覆盖即丢失，脚本会先提示）
#
# 为什么需要它：
#   客户端是独立 CMake 工程（方案书 12.7），工程内自带一份 sgs_core/ 源码副本，
#   使其迁出独立建仓后仍能编译。但规则库只有插件侧一个权威源，故需单向同步。
#
# ---------------------------------------------------------------------------
# ★★ 路径一律可配置、禁止写死（客户端牵出独立建仓后仍要能跑）★★
#
# 解析优先级（高 → 低）：
#   1) 命令行参数      --src <dir> / --dst <dir>
#   2) 环境变量        SGS_CORE_SRC / SGS_CORE_DST
#   3) 配置文件        <本脚本同目录>/sync_sgs_core.conf   （KEY=VALUE，见下）
#   4) 自动探测        以本脚本位置为基准推断（仅在 1~3 都未给时兜底）
#
# 自动探测规则（以脚本自身路径为准，不依赖调用时的 CWD）：
#   脚本位于  <client>/tools/sync_sgs_core.sh
#   → DST = <client>/sgs_core
#   → SRC = <client>/../sanguosha_cpp_plugin/sgs_core      （同仓相邻工程，开发期默认）
#   若牵出独立建仓（旁边没有插件工程），自动探测会失败并提示你显式指定 --src。
#
# 配置文件样例（tools/sync_sgs_core.conf，本文件不入库也可）：
#   SGS_CORE_SRC=/d/trae_project/GalaxyFramework/examples/sanguosha_cpp_plugin/sgs_core
#   SGS_CORE_DST=/d/trae_project/GalaxyFramework/examples/sanguosha_client/sgs_core
# ---------------------------------------------------------------------------
#
# 用法：
#   ./tools/sync_sgs_core.sh                    # 常规同步（先 --check 语义的预检）
#   ./tools/sync_sgs_core.sh --dry-run          # 只报告差异，不写文件
#   ./tools/sync_sgs_core.sh --force            # 跳过版本比较，强制覆盖
#   ./tools/sync_sgs_core.sh --src <dir> --dst <dir>
#   ./tools/sync_sgs_core.sh --help
#
# 退出码：
#   0 同步成功（或无差异）
#   1 参数/路径错误
#   2 版本比较异常（源版本低于副本，疑似反向同步）
#   3 副本存在本地修改且未加 --force（保护，防止覆盖改动）

set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# ---------- 1) 读配置文件（优先级 3） ----------
CONF_FILE="${SCRIPT_DIR}/sync_sgs_core.conf"
CONF_SRC=""; CONF_DST=""
if [ -f "$CONF_FILE" ]; then
    # 只取 KEY=VALUE 形式的 SGS_CORE_SRC / SGS_CORE_DST，忽略注释与空行
    CONF_SRC="$(sed -n 's/^[[:space:]]*SGS_CORE_SRC[[:space:]]*=[[:space:]]*//p' "$CONF_FILE" | tail -n1 | tr -d '\r')"
    CONF_DST="$(sed -n 's/^[[:space:]]*SGS_CORE_DST[[:space:]]*=[[:space:]]*//p' "$CONF_FILE" | tail -n1 | tr -d '\r')"
fi

# ---------- 2) 自动探测（优先级 4，兜底） ----------
CLIENT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
AUTO_DST="${CLIENT_ROOT}/sgs_core"
AUTO_SRC="$(cd "${CLIENT_ROOT}/../sanguosha_cpp_plugin/sgs_core" 2>/dev/null && pwd || echo "")"

# ---------- 3) 环境变量（优先级 2） ----------
ENV_SRC="${SGS_CORE_SRC:-}"
ENV_DST="${SGS_CORE_DST:-}"

# ---------- 4) 命令行参数（优先级 1） ----------
CLI_SRC=""; CLI_DST=""
DRY_RUN=0; FORCE=0

usage() {
    sed -n '2,50p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
    exit 0
}

while [ $# -gt 0 ]; do
    case "$1" in
        --src)     CLI_SRC="${2:-}"; shift 2 ;;
        --dst)     CLI_DST="${2:-}"; shift 2 ;;
        --dry-run) DRY_RUN=1; shift ;;
        --force)   FORCE=1; shift ;;
        -h|--help) usage ;;
        *) echo "未知参数：$1（用 --help 查看用法）" >&2; exit 1 ;;
    esac
done

# ---------- 5) 按优先级定案 ----------
SRC="${CLI_SRC:-${ENV_SRC:-${CONF_SRC:-${AUTO_SRC}}}}"
DST="${CLI_DST:-${ENV_DST:-${CONF_DST:-${AUTO_DST}}}}"

# ---------- 6) 校验 ----------
if [ -z "${SRC}" ]; then
    echo "错误：未指定权威源路径，且自动探测失败（旁边没有 sanguosha_cpp_plugin 工程）。" >&2
    echo "      请用 --src 指定，或设置环境变量 SGS_CORE_SRC，或写 ${CONF_FILE}" >&2
    exit 1
fi
if [ ! -f "${SRC}/CMakeLists.txt" ] || [ ! -f "${SRC}/include/sgs/version.h" ]; then
    echo "错误：权威源路径不像 sgs_core（缺 CMakeLists.txt 或 include/sgs/version.h）：${SRC}" >&2
    exit 1
fi
if [ ! -d "${DST}" ]; then
    echo "错误：客户端副本目录不存在：${DST}" >&2
    exit 1
fi
if [ "$(cd "$SRC" && pwd)" = "$(cd "$DST" && pwd)" ]; then
    echo "错误：源与目的相同，拒绝执行（${SRC}）" >&2
    exit 1
fi

# ---------- 7) 版本比较（方案书 2.4 ④：比较 SGS_CORE_VERSION） ----------
ver_of() {
    sed -n 's/^[[:space:]]*#define[[:space:]]*SGS_CORE_VERSION[[:space:]]*"\([^"]*\)".*/\1/p' "$1" \
        | tail -n1 | tr -d '\r'
}
SRC_VER="$(ver_of "${SRC}/include/sgs/version.h")"
DST_VER="$(ver_of "${DST}/include/sgs/version.h")"
[ -n "${SRC_VER}" ] || { echo "错误：无法从权威源解析 SGS_CORE_VERSION" >&2; exit 1; }

echo "[sync] 权威源 SRC = ${SRC}"
echo "[sync] 副本   DST = ${DST}"
echo "[sync] 版本：SRC=${SRC_VER}  DST=${DST_VER:-<无>}"

if [ -n "${DST_VER}" ] && [ "${SRC_VER}" = "${DST_VER}" ] && [ "${FORCE}" -eq 0 ]; then
    echo "[sync] 版本一致（${SRC_VER}）——按方案书语义，同版本只同步内容差异。"
fi

# 防反向：源版本低于副本版本，高度疑似把副本当源了
if [ -n "${DST_VER}" ] && [ "${SRC_VER}" != "${DST_VER}" ] && [ "${FORCE}" -eq 0 ]; then
    lower="$(printf '%s\n%s\n' "${SRC_VER}" "${DST_VER}" | sort -V | head -n1)"
    if [ "${lower}" = "${SRC_VER}" ]; then
        echo "警告：权威源版本(${SRC_VER}) 低于副本(${DST_VER})，疑似反向同步。" >&2
        echo "      确认无误请加 --force。" >&2
        exit 2
    fi
fi

# ---------- 8) 副本本地改动保护 ----------
#   副本是只读的；若有人就地改过，覆盖前必须显式 --force。
#   判定：副本内存在比最后一次同步更新的文件（用 .sync_stamp 时间戳比对）
STAMP="${DST}/.sync_stamp"
if [ -f "${STAMP}" ] && [ "${FORCE}" -eq 0 ]; then
    newer="$(find "${DST}" -type f -newer "${STAMP}" -not -name '.sync_stamp' 2>/dev/null | head -n5)"
    if [ -n "${newer}" ]; then
        echo "警告：副本存在本地修改（方案书禁止就地修改客户端副本），例如：" >&2
        echo "${newer}" | sed 's/^/      /' >&2
        echo "      确认要丢弃这些改动请加 --force。" >&2
        exit 3
    fi
fi

# ---------- 9) 差异报告 ----------
diff_out="$(diff -rq "${SRC}" "${DST}" 2>/dev/null || true)"
if [ -z "${diff_out}" ]; then
    echo "[sync] 无差异，无需同步。"
    exit 0
fi
echo "[sync] 差异（仅 SRC→DST 方向）："
echo "${diff_out}" | sed 's/^/      /' | head -n 40
n="$(echo "${diff_out}" | wc -l | tr -d ' ')"
[ "${n}" -gt 40 ] && echo "      ...（共 ${n} 条）"

if [ "${DRY_RUN}" -eq 1 ]; then
    echo "[sync] --dry-run：未写入任何文件。"
    exit 0
fi

# ---------- 10) 单向覆盖（rsync 优先，无则 cp 兜底） ----------
#   说明：不用 rsync --delete 的“删 dst 独有文件”语义会因 .sync_stamp 等
#   辅助文件误删，故采用“先清空副本、再整体复制”的等价做法。
if command -v rsync >/dev/null 2>&1; then
    rsync -a --delete --exclude '.sync_stamp' "${SRC}/" "${DST}/"
else
    find "${DST}" -mindepth 1 -maxdepth 1 -not -name '.sync_stamp' -exec rm -rf {} +
    cp -R "${SRC}/." "${DST}/"
fi

: > "${STAMP}"
echo "[sync] 完成：${SRC_VER} → ${DST}"
echo "[sync] 提示：客户端副本为只读语义，请勿就地修改（方案书 2.4 ④）。"
exit 0
