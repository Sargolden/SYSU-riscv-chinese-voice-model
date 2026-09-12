#!/bin/bash
# ==========================================================================
# 实验指标采集脚本 — 对比不同模型 / 硬件加速（provider）/ 线程配置
#
# 原理：
#   复用 voice_bot 自带的 --test-llm / --test-asr / --test-tts 自测模式，
#   逐组拉起进程、解析其 stdout 中的计时行，同时从 /proc 采样资源占用，
#   全部实验跑完后输出一个聚合 CSV + 终端汇总表。
#
# 采集指标：
#   LLM : 模型加载耗时、每轮 tokens / ms/token / tok/s、
#         prefill / decode / sample 分项耗时、首 token 延迟估算
#         （ttft_ms_est ≈ prefill + 1×decode + 1×sample，即"首字回答时间"）
#   ASR : 音频时长 / 处理耗时 / RTF
#   TTS : 每句合成耗时 / 音频时长 / RTF
#   资源: 进程 CPU%（avg/max）、整机 CPU%（avg/max）、RSS 峰值、温度峰值
#
# 用法:
#   run_experiments.sh [-m 矩阵文件] [-b voice_bot路径] [-o 输出目录]
#                      [-r 重复次数] [-i 采样间隔秒] [-t 单实验超时秒]
#                      [-p "提问"]... [-w asr.wav] [-x "TTS文本"] [-h]
#
#   -m 文件   实验矩阵，每行: 标签 | 模式(llm|asr|tts) | 附加voice_bot参数
#             （# 开头为注释；不给 -m 则跑内置默认三组）
#             矩阵中的模型路径相对于 voice_bot 所在构建目录（../models/...）
#   -b 路径   voice_bot 二进制（默认按机器架构自动选 build_riscv/ 或 build/）
#   -o 目录   输出目录（默认 ./experiment_logs）
#   -r 次数   每组实验重复次数（默认 1，建议 3 取均值更稳）
#   -i 秒     资源采样间隔（默认 0.5）
#   -t 秒     单实验超时（默认 600，超时 kill 并记 exit_code=124）
#   -p "提问" LLM 测试提问，可多次给出 = 多轮（默认内置两轮中文提问）
#   -w wav    ASR 测试音频（默认自动找 models/.../sense-voice.../test_wavs/zh.wav）
#   -x "文本" TTS 测试文本（默认内置一句中文）
#
# 输出:
#   <输出目录>/exp_<时间戳>.csv      — 一行 = 某组实验的一轮（LLM）/一句（TTS）/一次（ASR）
#   <输出目录>/<时间戳>_<标签>_<模式>_r<重复>.log — 每组实验的完整 stdout
#   CSV 顶部 # 行为环境元信息；终端最后打印按标签聚合的汇总表
#
# 示例:
#   bash scripts/run_experiments.sh -m scripts/experiment_matrix.example.tsv -r 3
#   bash scripts/run_experiments.sh -p "介绍一下中山大学" -t 300   # 快速单测
# ==========================================================================
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# ---------- 参数 ----------
MATRIX=""
BIN=""
OUTDIR="./experiment_logs"
REPEAT=1
INTERVAL=0.5
TIMEOUT=600
PROMPTS=()
WAV=""
TEXT="你好，很高兴见到你，今天过得怎么样？"

usage() { grep '^#' "$0" | grep -v '^#!' | sed 's/^# \{0,1\}//'; exit 0; }

while [ $# -gt 0 ]; do
    case "$1" in
        -m) MATRIX="$2"; shift 2;;
        -b) BIN="$2"; shift 2;;
        -o) OUTDIR="$2"; shift 2;;
        -r) REPEAT="$2"; shift 2;;
        -i) INTERVAL="$2"; shift 2;;
        -t) TIMEOUT="$2"; shift 2;;
        -p) PROMPTS+=("$2"); shift 2;;
        -w) WAV="$2"; shift 2;;
        -x) TEXT="$2"; shift 2;;
        -h|--help) usage;;
        *) echo "未知参数: $1" >&2; usage;;
    esac
done

# ---------- 默认值补全 ----------
if [ -z "$BIN" ]; then
    if [ "$(uname -m)" = "riscv64" ]; then
        BIN="$REPO_ROOT/build_riscv/voice_bot"
    else
        BIN="$REPO_ROOT/build/voice_bot"
    fi
fi
if [ ! -x "$BIN" ]; then
    echo "错误: $BIN 不存在或不可执行（先构建，或用 -b 指定）" >&2
    exit 1
fi
BIN_DIR="$(cd "$(dirname "$BIN")" && pwd)"
BIN="$BIN_DIR/$(basename "$BIN")"   # 绝对路径

if [ ${#PROMPTS[@]} -eq 0 ]; then
    PROMPTS=("用三句话介绍一下中山大学" "它有哪些王牌专业？")
fi

if [ -z "$WAV" ]; then
    for cand in "$BIN_DIR"/../models/sherpa-onnx-sense-voice-*/test_wavs/zh.wav; do
        [ -f "$cand" ] && WAV="$cand" && break
    done
fi

mkdir -p "$OUTDIR"
OUTDIR="$(cd "$OUTDIR" && pwd)"

TS="$(date +%Y%m%d_%H%M%S)"
CSV="$OUTDIR/exp_$TS.csv"
HZ=$(getconf CLK_TCK 2>/dev/null || echo 100)

# ---------- CSV 头（含环境元信息注释行） ----------
{
    echo "# experiment_log v1"
    echo "# date=$(date '+%Y-%m-%d %H:%M:%S') host=$(hostname) arch=$(uname -m) ncores=$(nproc) kernel=$(uname -r)"
    echo "# bin=$BIN"
    echo "# git=$(git -C "$REPO_ROOT" rev-parse --short HEAD 2>/dev/null || echo n/a)"
    echo "# llm_prompts=$(IFS=';'; echo "${PROMPTS[*]}")"
    echo "# asr_wav=$WAV"
    echo "# tts_text=$TEXT"
    echo "# repeat=$REPEAT interval=$INTERVAL timeout=$TIMEOUT"
    echo "label,mode,model,rep,round,load_s,gen_s,tokens,ms_per_token,tok_per_s,prefill_ms,decode_ms_per_tok,sample_ms_per_tok,ttft_ms_est,audio_s,proc_s,rtf,proc_cpu_avg_pct,proc_cpu_max_pct,sys_cpu_avg_pct,sys_cpu_max_pct,rss_peak_mb,temp_max_c,exit_code,log_file"
} > "$CSV"

# ---------- 从参数中提取模型名 ----------
extract_model() {
    local mode="$1"; shift
    local flag=""
    case "$mode" in
        llm) flag="--llm-model";;
        asr) flag="--asr-model";;
        tts) flag="--tts-model";;
    esac
    local prev=""
    local a
    for a in "$@"; do
        if [ "$prev" = "$flag" ]; then basename "$a"; return; fi
        prev="$a"
    done
    echo "default"
}

# ---------- 单组实验 ----------
run_experiment() {
    local label="$1" mode="$2" extra="$3" rep="$4"

    local args=()
    case "$mode" in
        llm) args+=(--test-llm "${PROMPTS[@]}");;
        asr)
            if [ -z "$WAV" ] || [ ! -f "$WAV" ]; then
                echo "[skip] $label: 无 ASR 测试音频（用 -w 指定）" >&2
                return
            fi
            args+=(--test-asr "$WAV");;
        tts) args+=(--test-tts "$TEXT");;
        *) echo "[skip] $label: 未知模式 '$mode'" >&2; return;;
    esac
    local ea=()
    [ -n "$extra" ] && read -ra ea <<< "$extra"
    args+=("${ea[@]}")

    local model; model=$(extract_model "$mode" "${args[@]}")
    local safe_label; safe_label=$(echo "$label" | tr -c 'A-Za-z0-9._-' '_')
    local log="$OUTDIR/${TS}_${safe_label}_${mode}_r${rep}.log"
    local samples="$OUTDIR/.samples_$$"

    echo "==> [$label] rep=$rep mode=$mode model=$model"
    echo "    cmd: $(basename "$BIN") ${args[*]}"

    # ---- 启动被测进程（cwd = 构建目录，保证 ../models 相对路径有效）----
    cd "$BIN_DIR" || exit 1
    "$BIN" "${args[@]}" > "$log" 2>&1 &
    local pid=$!
    cd - > /dev/null || exit 1

    # ---- 起始快照 ----
    local u0 tk0 sb0 st0
    u0=$(cut -d' ' -f1 /proc/uptime)
    tk0=$(awk '{print $14+$15}' /proc/$pid/stat 2>/dev/null || echo 0)
    read -r _ su sn ss si sio sir sist sst _ <<< "$(grep '^cpu ' /proc/stat)"
    sb0=$((su+sn+ss+sir+sist+sst)); st0=$((su+sn+ss+si+sio+sir+sist+sst))

    # ---- 采样循环（顺带看门狗超时 kill）----
    : > "$samples"
    local killed=0
    while kill -0 "$pid" 2>/dev/null; do
        sleep "$INTERVAL"
        kill -0 "$pid" 2>/dev/null || break
        local up tk rss temp tt z
        up=$(cut -d' ' -f1 /proc/uptime)
        tk=$(awk '{print $14+$15}' /proc/$pid/stat 2>/dev/null)
        [ -z "$tk" ] && break
        rss=$(awk '/VmRSS/{print $2}' /proc/$pid/status 2>/dev/null); rss=${rss:-0}
        temp=0
        for z in /sys/class/thermal/thermal_zone*/temp; do
            [ -e "$z" ] || continue
            tt=$(cat "$z" 2>/dev/null)
            case "$tt" in ''|*[!0-9]*) continue;; esac
            [ "$tt" -gt "$temp" ] && temp=$tt
        done
        read -r _ su sn ss si sio sir sist sst _ <<< "$(grep '^cpu ' /proc/stat)"
        echo "$up $tk $rss $temp $((su+sn+ss+sir+sist+sst)) $((su+sn+ss+si+sio+sir+sist+sst))" >> "$samples"

        if awk -v u="$up" -v u0="$u0" -v t="$TIMEOUT" 'BEGIN{exit !(u-u0>t)}'; then
            echo "    [timeout] 超过 ${TIMEOUT}s，kill PID=$pid"
            kill "$pid" 2>/dev/null
            sleep 2
            kill -9 "$pid" 2>/dev/null
            killed=1
            break
        fi
    done

    local ec=0
    wait "$pid" 2>/dev/null || ec=$?
    [ "$killed" -eq 1 ] && ec=124

    # ---- 采样汇总：进程/整机 CPU%（avg/max）、RSS 峰值 MB、温度峰值 °C ----
    local pcavg pcmax scavg scmax rssmb tempc
    read -r pcavg pcmax scavg scmax rssmb tempc <<< "$(
        awk -v hz="$HZ" -v pu="$u0" -v pk="$tk0" -v psb="$sb0" -v pst="$st0" '
        {
            dt=$1-pu
            if (dt>0.001) {
                pc=($2-pk)*100/(dt*hz); psum+=pc; np++
                if (pc>pm) pm=pc
                dsb=$5-psb; dst=$6-pst
                if (dst>0) {
                    sc=dsb*100/dst; ssum+=sc; ns++
                    if (sc>sm) sm=sc
                }
            }
            if ($3+0>rss) rss=$3+0
            if ($4+0>tmp) tmp=$4+0
            pu=$1; pk=$2; psb=$5; pst=$6
        }
        END { printf "%.1f %.1f %.1f %.1f %.0f %.1f",
              (np?psum/np:0), pm+0, (ns?ssum/ns:0), sm+0, rss/1024, tmp/1000 }' "$samples"
    )"
    rm -f "$samples"

    # ---- 解析 stdout，按模式写 CSV 行 ----
    # 25 列: label,mode,model,rep,round,load_s,gen_s,tokens,ms_per_token,tok_per_s,
    #        prefill_ms,decode_ms_per_tok,sample_ms_per_tok,ttft_ms_est,
    #        audio_s,proc_s,rtf, proc_cpu_avg,proc_cpu_max,sys_cpu_avg,sys_cpu_max,
    #        rss_peak_mb,temp_max_c,exit_code,log_file
    # emit_row 参数: round load_s gen_s tokens ms_per_tok tok_per_s prefill decode
    #                sample ttft audio_s proc_s rtf（空串 = 该模式无此指标）
    # 用位置参数 + IFS 拼接，避免手写逗号串数错列
    emit_row() {
        local row=("$label" "$mode" "$model" "$rep" "$1" "$2" "$3" "$4" "$5" "$6"
                   "$7" "$8" "$9" "${10}" "${11}" "${12}" "${13}"
                   "$pcavg" "$pcmax" "$scavg" "$scmax" "$rssmb" "$tempc" "$ec"
                   "$(basename "$log")")
        local IFS=,
        echo "${row[*]}" >> "$CSV"
    }

    case "$mode" in
        llm)
            local load_s
            load_s=$(sed -nE 's/.*\[test-llm\] 模型加载 ([0-9.]+)s.*/\1/p' "$log" | tail -1)
            local rounds parts
            mapfile -t rounds < <(sed -nE 's/.*\[test-llm\] 第([0-9]+)轮 \| 生成 ([0-9.]+)s \| tokens=([0-9]+) \| ([0-9.]+) ms\/token \(([0-9.]+) tok\/s\).*/\1 \2 \3 \4 \5/p' "$log")
            mapfile -t parts < <(sed -nE 's/.*\[LLM\] 分项耗时: prefill ([0-9.]+)ms \| decode ([0-9.]+)ms\/tok \| sample ([0-9.]+)ms\/tok.*/\1 \2 \3/p' "$log")
            if [ ${#rounds[@]} -eq 0 ]; then
                emit_row "" "$load_s" "" "" "" "" "" "" "" "" "" "" ""
            fi
            local i
            for i in "${!rounds[@]}"; do
                local rnd gen_s tokens mspt toks
                read -r rnd gen_s tokens mspt toks <<< "${rounds[$i]}"
                local pre="" dec="" smp="" ttft=""
                if [ "$i" -lt "${#parts[@]}" ]; then
                    read -r pre dec smp <<< "${parts[$i]}"
                    ttft=$(awk -v a="$pre" -v b="$dec" -v c="$smp" 'BEGIN{printf "%.1f", a+b+c}')
                fi
                emit_row "$rnd" "$load_s" "$gen_s" "$tokens" "$mspt" "$toks" "$pre" "$dec" "$smp" "$ttft" "" "" ""
            done
            ;;
        asr)
            local got=0
            while read -r audio_s proc_s rtf; do
                [ -z "$audio_s" ] && continue
                got=1
                emit_row "1" "" "" "" "" "" "" "" "" "" "$audio_s" "$proc_s" "$rtf"
            done < <(sed -nE 's/.*\[test-asr\] 音频 ([0-9.]+)s \| 处理 ([0-9.]+)s \| RTF=([0-9.]+).*/\1 \2 \3/p' "$log")
            [ "$got" -eq 0 ] && emit_row "1" "" "" "" "" "" "" "" "" "" "" "" ""
            ;;
        tts)
            local n=0 idx ms audio_s rtf
            while read -r idx ms audio_s rtf; do
                [ -z "$idx" ] && continue
                n=$((n+1))
                emit_row "$idx" "" "" "" "" "" "" "" "" "" "$audio_s" \
                    "$(awk -v m="$ms" 'BEGIN{printf "%.3f", m/1000}')" "$rtf"
            done < <(sed -nE 's/.*\[test-tts\] 第([0-9]+)句 \| ([0-9.]+)ms \| 音频 ([0-9.]+)s \| RTF=([0-9.]+).*/\1 \2 \3 \4/p' "$log")
            [ "$n" -eq 0 ] && emit_row "1" "" "" "" "" "" "" "" "" "" "" "" ""
            ;;
    esac

    echo "    done: exit=$ec cpu=${pcavg}% rss_peak=${rssmb}MB temp_max=${tempc}C log=$(basename "$log")"
    sleep 2   # 组间冷却，避免上一组余热/缓存干扰
}

# ---------- 实验矩阵 ----------
run_matrix() {
    local label mode extra rep
    while IFS= read -r line; do
        line="${line%%#*}"                       # 去注释
        line="$(echo "$line" | sed 's/^[[:space:]]*//;s/[[:space:]]*$//')"
        [ -z "$line" ] && continue
        label="$(echo "$line" | cut -d'|' -f1 | sed 's/^[[:space:]]*//;s/[[:space:]]*$//')"
        mode="$(echo "$line"  | cut -d'|' -f2 | sed 's/^[[:space:]]*//;s/[[:space:]]*$//')"
        extra="$(echo "$line" | cut -d'|' -f3- | sed 's/^[[:space:]]*//;s/[[:space:]]*$//')"
        for ((rep=1; rep<=REPEAT; rep++)); do
            run_experiment "$label" "$mode" "$extra" "$rep"
        done
    done
}

if [ -n "$MATRIX" ]; then
    [ ! -f "$MATRIX" ] && { echo "错误: 矩阵文件 $MATRIX 不存在" >&2; exit 1; }
    run_matrix < "$MATRIX"
else
    echo "[info] 未指定 -m 矩阵文件，跑内置默认实验（LLM/TTS/ASR 各一组，默认模型）"
    run_matrix <<'EOF'
llm-default | llm |
tts-default | tts |
asr-default | asr |
EOF
fi

# ---------- 汇总表 ----------
echo
echo "==================== 实验汇总 ===================="
awk -F, '
/^#/ {next}
NR==1 || $1=="label" {next}
{
    k=$1 SUBSEP $2; lbl[k]=$1; mod[k]=$2; n[k]++
    if ($10+0>0) { tok[k]+=$10;  tokn[k]++ }
    if ($14+0>0) { ttft[k]+=$14; ttftn[k]++ }
    if ($17+0>0) { rtf[k]+=$17;  rtfn[k]++ }
    if ($18!="") { cpu[k]+=$18;  cpun[k]++ }
    if ($22+0>0 && $22+0>rss[k]) rss[k]=$22
}
END {
    printf "%-24s %-5s %4s %10s %12s %9s %8s %10s\n", "label","mode","rows","tok/s_avg","ttft_ms_avg","rtf_avg","cpu%_avg","rss_peak_MB"
    for (k in n) {
        printf "%-24s %-5s %4d %10s %12s %9s %8s %10s\n",
            lbl[k], mod[k], n[k],
            (tokn[k]  ? sprintf("%.2f", tok[k]/tokn[k])   : "-"),
            (ttftn[k] ? sprintf("%.0f", ttft[k]/ttftn[k]) : "-"),
            (rtfn[k]  ? sprintf("%.3f", rtf[k]/rtfn[k])   : "-"),
            (cpun[k]  ? sprintf("%.0f", cpu[k]/cpun[k])   : "-"),
            (rss[k]   ? sprintf("%.0f", rss[k])           : "-")
    }
}' "$CSV" | { read -r h; echo "$h"; sort; } | column -t 2>/dev/null || true

echo
echo "数据: $CSV"
echo "（CSV 顶部 # 行为环境元信息；pandas 读取: pd.read_csv(path, comment='#')）"
