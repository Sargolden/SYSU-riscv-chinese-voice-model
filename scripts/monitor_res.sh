#!/bin/bash
# ==========================================================================
# 资源占用监测脚本 — MilkV Jupiter M1 (SpacemiT X60, 8 核)
#
# 直接读 /proc 与 sysfs，无外部依赖（不依赖 sysstat）。
# 每 tick 输出一行 CSV：负载 / 内存 / RSS / 每核 CPU% / 每核频率 / 温度 /
# voice_bot 各线程 CPU%（线程需为打过 pthread_setname_np 命名补丁的新二进制）。
#
# 用法:
#   monitor_res.sh [-p PID] [-c "cmd ..."] [-i 秒] [-d 秒] [-o 输出目录] [-e] [-h]
#     -p PID    挂接已有进程（默认自动 pgrep voice_bot）
#     -c "cmd"  自启动被监测命令（自动找其 PID）
#     -i 秒     采样间隔（默认 1）
#     -d 秒     采集时长（默认 0 = 无限，Ctrl+C 结束）
#     -o 目录   输出目录（默认 /root/voice_bot/logs）
#     -e        启动命令时注入 SPACEMIT_EP_DEBUG_PROFILE=monitor（EP 子图耗时 json）
#     -h        帮助
#
# 输出: <outdir>/res_YYYYmmdd_HHMMSS.csv + 结束时的 stdout 摘要
# 分析: 拉到开发机用 scripts/analyze_res.py 生成报告
# ==========================================================================
set -u

INTERVAL=1
DURATION=0
OUTDIR="/root/voice_bot/logs"
PID=""
CMD=""
EP_PROFILE=0

usage() {
    grep '^#' "$0" | grep -v '^#!' | sed 's/^# \{0,1\}//'
    exit 0
}

while [ $# -gt 0 ]; do
    case "$1" in
        -p) PID="$2"; shift 2;;
        -c) CMD="$2"; shift 2;;
        -i) INTERVAL="$2"; shift 2;;
        -d) DURATION="$2"; shift 2;;
        -o) OUTDIR="$2"; shift 2;;
        -e) EP_PROFILE=1; shift;;
        -h|--help) usage;;
        *) echo "未知参数: $1"; usage;;
    esac
done

mkdir -p "$OUTDIR"

# ---------------- 启动被监测命令 ----------------
if [ -n "$CMD" ]; then
    STDOUT_LOG="$OUTDIR/voice_bot.stdout.log"
    echo "[monitor] 启动: $CMD（stdout -> $STDOUT_LOG）"
    if [ "$EP_PROFILE" -eq 1 ]; then
        SPACEMIT_EP_DEBUG_PROFILE=monitor nohup bash -c "$CMD" > "$STDOUT_LOG" 2>&1 &
    else
        nohup bash -c "$CMD" > "$STDOUT_LOG" 2>&1 &
    fi
    sleep 3
    PID=$(pgrep -x voice_bot | head -1)
    [ -z "$PID" ] && PID=$(pgrep -f voice_bot | head -1)
    if [ -z "$PID" ]; then
        echo "[monitor] 错误: 启动后未找到 voice_bot 进程（检查 $STDOUT_LOG）" >&2
        exit 1
    fi
    echo "[monitor] 已启动, PID=$PID"
fi

# ---------------- 挂接已有进程 ----------------
if [ -z "$PID" ]; then
    PID=$(pgrep -x voice_bot | head -1)
    [ -z "$PID" ] && PID=$(pgrep -f voice_bot | head -1)
fi
if [ -z "$PID" ] || ! [ -d "/proc/$PID" ]; then
    echo "[monitor] 错误: 找不到 voice_bot 进程（用 -p PID 或 -c 启动）" >&2
    exit 1
fi
echo "[monitor] 监测 PID=$PID, 间隔 ${INTERVAL}s, 输出 $OUTDIR"

NCORES=$(nproc)
CSV="$OUTDIR/res_$(date +%Y%m%d_%H%M%S).csv"

# ---------------- CSV 表头 ----------------
{
    printf 'ts,load1,mem_used_kb,mem_avail_kb,rss_kb,proc_cpu_pct'
    for ((c=0; c<NCORES; c++)); do printf ',core%d_pct' "$c"; done
    for ((c=0; c<NCORES; c++)); do printf ',freq%d_khz' "$c"; done
    printf ',temp_max_mC,threads\n'
} > "$CSV"

# ---------------- 采样循环 ----------------
tick=0
t_start=$(date +%s)
finish() {
    echo; echo "[monitor] 已停止, 共 $tick 个采样点, 数据: $CSV"
    exit 0
}
trap finish INT TERM

prev_stat=()      # 每核: u n s io ir si st idle(不含 iowait)
prev_ticks=()     # 每线程: utime stime
prev_proc=0

HZ=$(getconf CLK_TCK 2>/dev/null || echo 100)
proc_now=0

while true; do
    # ---- 每核 CPU 快照 ----
    idx=0
    cur_stat=()
    while read -r name u n s i io ir si st gi; do
        [ "$name" = "cpu" ] && continue   # cpu 总计行跳过（用分核）
        busy=$((u + n + s + ir + si + st))
        total=$((u + n + s + i + io + ir + si + st))
        cur_stat[$idx]=$busy
        cur_total[$idx]=$total
        idx=$((idx + 1))
    done < <(grep -E '^cpu[0-9]+' /proc/stat)

    # ---- 线程快照 (PID 各线程) ----
    cur_ticks=()
    cur_comm=()
    cur_tid=()
    ti=0
    for tdir in /proc/$PID/task/*; do
        tid=$(basename "$tdir")
        [ "$tid" = "$PID" ] && continue   # 主线程单独算 process 级
        read -r -a st < "$tdir/stat" 2>/dev/null || continue
        comm=${st[1]#(}; comm=${comm%)}
        cur_tid[$ti]=$tid
        cur_comm[$ti]=$comm
        cur_ticks[$ti]=$(( ${st[13]} + ${st[14]} ))
        ti=$((ti + 1))
    done

    # ---- 内存 / RSS / 负载 / 频率 / 温度 ----
    mem_total=$(awk '/MemTotal/{print $2}' /proc/meminfo)
    mem_avail=$(awk '/MemAvailable/{print $2}' /proc/meminfo)
    rss=$(awk '/VmRSS/{print $2}' /proc/$PID/status 2>/dev/null)
    [ -z "$rss" ] && rss=0
    load1=$(cut -d' ' -f1 /proc/loadavg)
    freq=()
    for ((c=0; c<NCORES; c++)); do
        f=$(cat /sys/devices/system/cpu/cpu$c/cpufreq/scaling_cur_freq 2>/dev/null)
        freq[$c]=${f:-0}
    done
    temp_max=0
    for z in /sys/class/thermal/thermal_zone*/temp; do
        t=$(cat "$z" 2>/dev/null)
        [ -n "$t" ] && [ "$t" -gt "$temp_max" ] && temp_max=$t
    done

    # ---- 进程总 CPU ticks（全部线程 utime+stime 之和，随时可算） ----
    proc_now=0
    for ((i=0; i<ti; i++)); do proc_now=$((proc_now + ${cur_ticks[$i]})); done

    # ---- 计算差值（首 tick 只记快照不输出） ----
    if [ "$tick" -gt 0 ]; then
        ts=$(date +%H:%M:%S)
        mem_used=$((mem_total - mem_avail))

        # 每核 CPU%
        core_cols=()
        for ((c=0; c<NCORES; c++)); do
            d_busy=$(( ${cur_stat[$c]:-0} - ${prev_stat[$c]:-0} ))
            d_total=$(( ${cur_total[$c]:-0} - ${prev_total[$c]:-1} ))
            [ "$d_total" -le 0 ] && d_total=1
            core_cols[$c]=$(awk -v b=$d_busy -v t=$d_total 'BEGIN{printf "%.1f", b*100/t}')
        done

        # 进程总 CPU% = 全部线程 tick 差 / (间隔 * HZ) * 100
        d_proc=$((proc_now - prev_proc))
        proc_pct=$(awk -v d=$d_proc -v s=$INTERVAL -v hz=$HZ 'BEGIN{printf "%.1f", d*100/(s*hz)}')

        # 每线程 CPU%
        thr=""
        for ((i=0; i<ti; i++)); do
            d=$(( ${cur_ticks[$i]} - ${prev_ticks[$i]:-0} ))
            p=$(awk -v d=$d -v s=$INTERVAL -v hz=$HZ 'BEGIN{printf "%.1f", d*100/(s*hz)}')
            thr="${thr}${cur_tid[$i]}:${cur_comm[$i]}:${p};"
        done
        thr=${thr%;}   # 去末尾分号

        printf '%s,%s,%s,%s,%s,%s' "$ts" "$load1" "$mem_used" "$mem_avail" "$rss" "$proc_pct" >> "$CSV"
        for ((c=0; c<NCORES; c++)); do printf ',%s' "${core_cols[$c]}" >> "$CSV"; done
        for ((c=0; c<NCORES; c++)); do printf ',%s' "${freq[$c]}" >> "$CSV"; done
        printf ',%s,"%s"\n' "$temp_max" "$thr" >> "$CSV"
    fi

    # ---- 保存快照 ----
    for ((c=0; c<NCORES; c++)); do prev_stat[$c]=${cur_stat[$c]:-0}; prev_total[$c]=${cur_total[$c]:-0}; done
    prev_ticks=("${cur_ticks[@]}")
    prev_proc=$proc_now

    tick=$((tick + 1))
    [ "$DURATION" -gt 0 ] && [ $(( $(date +%s) - t_start )) -ge "$DURATION" ] && break
    sleep "$INTERVAL"
done

# ---------------- 结束摘要 ----------------
echo
echo "[monitor] 采集结束, $tick 个采样点"
if [ "$tick" -gt 1 ]; then
    awk -F, -v nc=$NCORES -v csv="$CSV" '
    NR==1 {next}
    {
        load+=$2; rss=$5; if ($5>rss_max) rss_max=$5;
        if ($NF+0>temp_max) temp_max=$NF+0;
        for (c=0;c<nc;c++) { core[c]+=$(6+c); if ($(6+c)>core_max[c]) core_max[c]=$(6+c); }
        for (c=0;c<nc;c++) { f=$(6+nc+c); if (f>0) { if (f<freq_min[c] || freq_min[c]==0) freq_min[c]=f; if (f>freq_max[c]) freq_max[c]=f; } }
        n++
    }
    END {
        printf "  平均每核占用: "; for (c=0;c<nc;c++) printf "core%d=%.0f%% ", c, core[c]/n; printf "\n"
        printf "  峰值每核占用: "; for (c=0;c<nc;c++) printf "core%d=%.0f%% ", c, core_max[c]; printf "\n"
        printf "  平均负载: %.2f | 峰值RSS: %.0fMB | 峰值温度: %.1fC\n", load/n, rss_max/1024, temp_max/1000
        printf "  频率范围(kHz): "; for (c=0;c<nc;c++) printf "core%d=%d-%d ", c, freq_min[c], freq_max[c]; printf "\n"
        printf "  详细报告: analyze_res.py %s\n", csv
    }' "$CSV"
fi
