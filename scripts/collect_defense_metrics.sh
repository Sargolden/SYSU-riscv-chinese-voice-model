#!/bin/bash
# ==========================================================================
# 答辩指标一键采集脚本 — 外部测量，不改交付代码
#
# 背景：2026-09-12 代码精简化删除了 --test-llm/--test-asr/--test-tts 与
# 分项计时，run_experiments.sh 随之失效。本脚本完全从进程外部采集：
# 对 voice_bot stdout 的每个写块打时间戳（script -T 或 python3 捕获），
# 再按日志标记（[ASR] Transcribing / [You]: / [AI]: / ESC[0m）还原本次
# 对话的分段耗时；叠加 llama-bench 裸基线、tts_bench RTF、monitor_res.sh
# 资源监测、objdump/readelf 的 IME 验证，自动汇总 report.md + summary.csv。
#
# 口径决策（2026-09-29）：changelog 中的历史数字为优化期 AI 会话所测，
# 未经答辩人亲自复现，不作答辩引用。PPT 数字全部来自本脚本的板上复测。
#
# 用法:
#   collect_defense_metrics.sh [all|env|ime|bench|tts|asr|dialog|report] [选项]
#     all     依次跑 env → ime → bench → tts → asr → dialog → report（默认）
#     env     环境快照（cpuinfo ISA / 频率 / 内存 / ini / 模型 / 二进制指纹）
#     ime     IME 生效验证（objdump vmadot 计数 + NEEDED/RPATH）
#     bench   llama-bench 裸模型基线（pp512/tg128，参数镜像运行时配置）
#             --ab 追加开关阶梯复测：f16+noFA → q8KV → q8KV+FA（优化贡献叙事）
#     tts     TTS RTF 复测（tools/tts_bench，配置与 src/TTS.cpp 一致）
#     asr     ASR RTF 复测（tools/asr_bench，配置与 src/ASR.cpp 一致，
#             固定 test_wavs/zh.wav 反复解码，输入可复现，并打印识别文本）
#     dialog  真实对话分段计时（ASR RTF / TTFT / 生成时长 / 字每秒）
#             + 资源监测 + 秒表首响手动录入
#     report  汇总已有产物生成 report.md + summary.csv
#
# 选项:
#   -b 路径    voice_bot 二进制（默认自动搜索 ./voice_bot、build*/ 等）
#   -i 路径    INI 配置（默认自动搜索 config/default.ini、boards/*.ini）
#   -m 路径    bench 用 gguf 模型（默认取 ini [models] llm）
#   --bench-bin 路径  llama-bench 二进制（默认 PATH 或 voice_bot 同目录）
#   --tts-bin 路径    tts_bench 二进制（默认 voice_bot 同目录或 build*/）
#   --asr-bin 路径    asr_bench 二进制（默认 voice_bot 同目录或 build*/）
#   --wav 路径        asr 阶段用测试音频（默认 <asr模型目录>/test_wavs/zh.wav）
#   --ab       bench 阶段追加开关阶梯（约多 2 组 × 数分钟）
#   -o 目录    输出目录（默认 ./defense_metrics/<时间戳>/；report 时指向已有目录）
#   -h         帮助
#
# 板上典型流程（MilkV Jupiter M1）:
#   scp scripts/collect_defense_metrics.sh scripts/monitor_res.sh 板:/root/voice_bot/
#   # 另需 llama-bench（deploy_bench.sh）与 tts_bench（cmake --build build_riscv
#   # --target tts_bench 后随 lib/ 一起 scp 到 voice_bot 同目录）
#   ssh 板 'cd /root/voice_bot && bash collect_defense_metrics.sh all --ab -b ./voice_bot'
#   结束后把 defense_metrics/<ts>/ 整个拉回开发机，report.md 即答辩数据底稿。
#
# 注意:
#   - dialog 阶段需要真实交互（麦克风说话，ESC 退出），无法无人值守
#   - 首响延迟（说完→首字出声）按 defense-qa §0 口径用秒表/录像测量后手动录入
# ==========================================================================
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"

# ---------- 参数 ----------
STAGE="all"
BIN=""
INI=""
MODEL=""
BENCH_BIN=""
TTS_BIN=""
ASR_BIN=""
WAV=""
AB=0
OUTDIR=""

usage() { grep '^#' "$0" | grep -v '^#!' | sed 's/^# \{0,1\}//'; exit 0; }

[ $# -ge 1 ] && case "$1" in
    all|env|ime|bench|tts|asr|dialog|report) STAGE="$1"; shift;;
    -h|--help) usage;;
esac

while [ $# -gt 0 ]; do
    case "$1" in
        -b) BIN="$2"; shift 2;;
        -i) INI="$2"; shift 2;;
        -m) MODEL="$2"; shift 2;;
        --bench-bin) BENCH_BIN="$2"; shift 2;;
        --tts-bin) TTS_BIN="$2"; shift 2;;
        --asr-bin) ASR_BIN="$2"; shift 2;;
        --wav) WAV="$2"; shift 2;;
        --ab) AB=1; shift;;
        -o) OUTDIR="$2"; shift 2;;
        -h|--help) usage;;
        *) echo "未知参数: $1" >&2; usage;;
    esac
done

# ---------- 输出目录 ----------
if [ -z "$OUTDIR" ]; then
    OUTDIR="./defense_metrics/$(date +%Y%m%d_%H%M%S)"
fi
mkdir -p "$OUTDIR"
OUTDIR="$(cd "$OUTDIR" && pwd)"

log()  { echo "[collect] $*"; }
warn() { echo "[collect][warn] $*" >&2; }
skip() { echo "[collect][skip] $*" | tee -a "$OUTDIR/skipped.txt"; }

# ---------- 定位 voice_bot ----------
find_binary() {
    if [ -n "$BIN" ]; then
        [ -x "$BIN" ] || { echo "错误: $BIN 不可执行" >&2; exit 1; }
    else
        local c
        for c in ./voice_bot ./voice_bot/voice_bot \
                 "$SCRIPT_DIR/../build/voice_bot" "$SCRIPT_DIR/../build/bin/voice_bot" \
                 "$SCRIPT_DIR/../build_riscv/voice_bot" "$SCRIPT_DIR/../build_vf2/voice_bot"; do
            if [ -x "$c" ]; then BIN="$c"; break; fi
        done
        [ -n "$BIN" ] || { echo "错误: 找不到 voice_bot，用 -b 指定" >&2; exit 1; }
    fi
    BIN="$(cd "$(dirname "$BIN")" && pwd)/$(basename "$BIN")"   # 绝对路径
}

# ---------- 定位 INI ----------
find_ini() {
    if [ -n "$INI" ]; then
        [ -f "$INI" ] || { echo "错误: $INI 不存在" >&2; exit 1; }
    else
        local bindir c
        bindir="$(dirname "$BIN")"
        for c in ./config/default.ini "$bindir/config/default.ini" \
                 "$bindir/../config/default.ini" \
                 "$SCRIPT_DIR/../boards/spacemit_x60.ini"; do
            if [ -f "$c" ]; then INI="$c"; break; fi
        done
    fi
    if [ -n "$INI" ]; then
        INI="$(cd "$(dirname "$INI")" && pwd)/$(basename "$INI")"   # 绝对路径
    fi
    # 找不到则留空：不传 --config，voice_bot 用内置默认
}

# ---------- 从 ini 读 [models] 下某个键 ----------
ini_model() {  # $1=key(llm|asr|tts)
    [ -n "$INI" ] || return 1
    awk -v key="$1" '
        /^\[models\]/ { s=1; next }
        /^\[/ { s=0 }
        s && $0 ~ "^" key "[[:space:]]*=" {
            sub(/^[^=]*=[[:space:]]*/, ""); print; exit
        }' "$INI"
}

# 相对路径按 voice_bot 所在目录解析（与运行时口径一致）
resolve_model_path() {  # $1=path
    case "$1" in
        /*) echo "$1";;
        *)  echo "$(dirname "$BIN")/$1";;
    esac
}

# ==========================================================================
# env 阶段：环境快照
# ==========================================================================
stage_env() {
    find_binary; find_ini
    local f="$OUTDIR/env_snapshot.txt"
    log "env: 写 $f"
    {
        echo "== 采集时间: $(date '+%Y-%m-%d %H:%M:%S %z')"
        echo "== 主机: $(hostname) | arch: $(uname -m) | kernel: $(uname -r) | ncores: $(nproc)"
        echo "== git: $(git -C "$SCRIPT_DIR/.." rev-parse --short HEAD 2>/dev/null || echo n/a)"
        echo
        echo "-- voice_bot 二进制 --"
        echo "path: $BIN"
        echo "sha256: $(sha256sum "$BIN" 2>/dev/null | cut -d' ' -f1)"
        ls -la "$BIN"
        echo
        echo "-- CPU --"
        if [ "$(uname -m)" = "riscv64" ]; then
            grep -E '^(processor|isa|uarch|mmu|hart)' /proc/cpuinfo | sort -u
            isa=$(grep -m1 '^isa' /proc/cpuinfo | cut -d: -f2-)
            case "$isa" in
                *rv64gcv*|*rv64imafdcv*) echo "ISA 核对: 含 RVV (vector) ✅";;
                *) echo "ISA 核对: 未见 RVV ❌";; 
            esac
            case "$isa" in
                *xsmtvdotii*) echo "ISA 核对: 含 SpacemiT IME (xsmtvdotii) ✅";;
                *) echo "ISA 核对: 未见 xsmtvdotii（cpuinfo 可能不暴露自定义扩展，以 objdump 为准）";;
            esac
        else
            grep -m1 'model name' /proc/cpuinfo
        fi
        echo
        echo "-- 频率/调频 --"
        for c in /sys/devices/system/cpu/cpu[0-9]*/cpufreq; do
            [ -d "$c" ] || continue
            cpu=$(basename "$(dirname "$c")")
            gov=$(cat "$c/scaling_governor" 2>/dev/null)
            cur=$(cat "$c/scaling_cur_freq" 2>/dev/null)
            maxf=$(cat "$c/cpuinfo_max_freq" 2>/dev/null)
            echo "$cpu: governor=$gov cur=${cur}kHz max=${maxf}kHz"
        done
        echo
        echo "-- 内存 --"
        grep -E 'MemTotal|MemAvailable' /proc/meminfo
        echo
        echo "-- 温度 --"
        for z in /sys/class/thermal/thermal_zone*/; do
            [ -f "$z/temp" ] || continue
            t=$(cat "$z/temp" 2>/dev/null)
            echo "$(cat "$z/type" 2>/dev/null): $((t/1000))C"
        done
        echo
        echo "-- 配置快照: ${INI:-（未找到，voice_bot 内置默认）} --"
        echo "-- 模型文件（相对 voice_bot 目录解析）--"
        local k p
        for k in llm asr tts; do
            p=$(ini_model "$k") || continue
            rp=$(resolve_model_path "$p")
            if [ -f "$rp" ]; then
                echo "$k: $p ($(du -h "$rp" | cut -f1))"
            elif [ -d "$rp" ]; then
                echo "$k: $p/ ($(du -sh "$rp" 2>/dev/null | cut -f1))"
            else
                echo "$k: $p (⚠️ 不存在: $rp)"
            fi
        done
    } > "$f"
    [ -n "$INI" ] && cp "$INI" "$OUTDIR/config_snapshot.ini"
    cat "$f"
}

# ==========================================================================
# ime 阶段：IME 生效验证
# ==========================================================================
stage_ime() {
    find_binary
    local f="$OUTDIR/ime_check.txt"
    log "ime: 写 $f"
    {
        echo "== IME 生效验证（$(date '+%Y-%m-%d %H:%M:%S')）=="
        echo
        echo "-- 动态链接（NEEDED / RPATH / RUNPATH）--"
        if command -v readelf >/dev/null; then
            readelf -d "$BIN" | grep -E 'NEEDED|RPATH|RUNPATH'
        else
            echo "readelf 不可用，跳过"
        fi
        echo
        echo "-- 关键库解析（ldd）--"
        ldd "$BIN" 2>/dev/null | grep -E 'spacemit|onnxruntime|ggml' || echo "（未匹配到 spacemit/onnxruntime/ggml 相关库）"
        echo
        # 找 libggml-cpu.so：先 ldd 解析，再按部署目录布局猜
        ggml=$(ldd "$BIN" 2>/dev/null | awk '/libggml-cpu/{print $3; exit}')
        if [ -z "$ggml" ]; then
            for c in "$(dirname "$BIN")/libggml-cpu.so" \
                     "$(dirname "$BIN")/lib/libggml-cpu.so" \
                     "$(dirname "$BIN")/../lib/libggml-cpu.so"; do
                [ -f "$c" ] && ggml="$c" && break
            done
        fi
        echo "-- IME 指令检查 --"
        if [ -z "$ggml" ] || [ ! -f "$ggml" ]; then
            echo "VERDICT: SKIP — 找不到 libggml-cpu.so"
        elif ! command -v objdump >/dev/null; then
            echo "VERDICT: SKIP — objdump 不可用（装 binutils，或在开发机用交叉 objdump）"
            echo "libggml-cpu: $ggml"
        else
            n=$(objdump -d "$ggml" 2>/dev/null | grep -c vmadot)
            echo "libggml-cpu: $ggml"
            echo "vmadot 指令命中数: $n"
            if [ "$n" -gt 0 ]; then
                echo "VERDICT: PASS — IME (xsmtvdotii) 矩阵指令已编入 ggml-cpu 后端"
            else
                echo "VERDICT: FAIL — 未检出 vmadot（x86 构建属预期；RISC-V 上需检查 IME 编译开关）"
            fi
        fi
    } > "$f"
    cat "$f"
}

# ==========================================================================
# bench 阶段：llama-bench 裸模型基线（--ab 追加开关阶梯复测）
# ==========================================================================
stage_bench() {
    find_binary; find_ini
    local f="$OUTDIR/bench_baseline.csv"

    if [ -z "$BENCH_BIN" ]; then
        for c in "$(command -v llama-bench 2>/dev/null)" \
                 "$(dirname "$BIN")/llama-bench" \
                 "$(dirname "$BIN")/../llama-bench" \
                 "$(dirname "$BIN")/bin/llama-bench"; do
            [ -n "$c" ] && [ -x "$c" ] && BENCH_BIN="$c" && break
        done
    fi
    if [ -z "$BENCH_BIN" ] || [ ! -x "$BENCH_BIN" ]; then
        skip "bench: 找不到 llama-bench（用 --bench-bin 指定，或先跑 deploy_bench.sh）"
        return 0
    fi

    if [ -z "$MODEL" ]; then
        MODEL=$(ini_model llm)
        [ -n "$MODEL" ] && MODEL=$(resolve_model_path "$MODEL")
    fi
    if [ -z "$MODEL" ] || [ ! -f "$MODEL" ]; then
        skip "bench: 找不到模型（用 -m 指定 gguf 路径）"
        return 0
    fi

    # 预设：标签|fa|ctk|ctv。默认只测最终配置；--ab 追加开关阶梯，
    # 用同板同模型复测"每个优化开关的贡献"（替代不可复现的历史对比数字）
    # 注意：llama.cpp 中 V cache 量化依赖 flash_attn（llama-context.cpp 报错
    # "V cache quantization requires flash_attn"），故中间档只能 K 量化 + noFA
    local presets="q8KV+FA(最终配置)|1|q8_0|q8_0"
    if [ "$AB" -eq 1 ]; then
        presets="f16+noFA(近似优化前)|0|f16|f16
q8K+noFA(仅K量化)|0|q8_0|f16
q8KV+FA(最终配置)|1|q8_0|q8_0"
    fi

    local first=1 label fa ctk ctv line
    while IFS= read -r line; do
        label="${line%%|*}"; line="${line#*|}"
        fa="${line%%|*}";    line="${line#*|}"
        ctk="${line%%|*}";   ctv="${line#*|}"
        log "bench: [$label] $(basename "$MODEL") fa=$fa ctk=$ctk ctv=$ctv（pp512/tg128 × 线程 4,8）"
        local tmp="$OUTDIR/.bench_$$.csv"
        if LD_LIBRARY_PATH="$(dirname "$BENCH_BIN"):$(dirname "$BIN"):$(dirname "$BIN")/lib:${LD_LIBRARY_PATH:-}" \
           "$BENCH_BIN" -m "$MODEL" -t 4,8 -p 512 -n 128 \
               -fa "$fa" -ctk "$ctk" -ctv "$ctv" -o csv 2>>"$OUTDIR/bench_stderr.log" > "$tmp"; then
            if [ "$first" -eq 1 ]; then
                { head -1 "$tmp" | sed 's/^/preset,/'; } > "$f"
                first=0
            fi
            tail -n +2 "$tmp" | sed "s/^/$label,/" >> "$f"
        else
            warn "bench: [$label] llama-bench 执行失败（见 bench_stderr.log）"
        fi
        rm -f "$tmp"
    done <<< "$presets"

    if [ -s "$f" ]; then
        log "bench: 完成 -> $f"
        cut -d',' -f1,2,3,4,5 "$f" | column -t -s',' 2>/dev/null || head -20 "$f"
    fi
}

# ==========================================================================
# tts 阶段：TTS RTF 复测（tools/tts_bench，配置与 src/TTS.cpp 一致）
# ==========================================================================
stage_tts() {
    find_binary; find_ini
    local f="$OUTDIR/tts_rtf.csv"
    local raw="$OUTDIR/tts_bench.log"

    if [ -z "$TTS_BIN" ]; then
        for c in ./tts_bench \
                 "$(dirname "$BIN")/tts_bench" \
                 "$(dirname "$BIN")/bin/tts_bench" \
                 "$SCRIPT_DIR/../build/tts_bench" \
                 "$SCRIPT_DIR/../build_riscv/tts_bench" \
                 "$SCRIPT_DIR/../build_vf2/tts_bench"; do
            [ -x "$c" ] && TTS_BIN="$c" && break
        done
    fi
    if [ -z "$TTS_BIN" ] || [ ! -x "$TTS_BIN" ]; then
        skip "tts: 找不到 tts_bench（cmake --build build_riscv --target tts_bench 后部署到 voice_bot 同目录，或用 --tts-bin 指定）"
        return 0
    fi

    local model
    model=$(ini_model tts)
    [ -n "$model" ] && model=$(resolve_model_path "$model")
    if [ -z "$model" ] || [ ! -d "$model" ]; then
        skip "tts: 找不到 TTS 模型目录（检查 ini [models] tts）"
        return 0
    fi

    local threads provider
    threads=$(awk '/^\[tts\]/,/^\[/' "$INI" 2>/dev/null | sed -n 's/^threads[[:space:]]*=[[:space:]]*//p' | head -1)
    provider=$(awk '/^\[tts\]/,/^\[/' "$INI" 2>/dev/null | sed -n 's/^provider[[:space:]]*=[[:space:]]*//p' | head -1)
    threads=${threads:-4}; provider=${provider:-cpu}

    log "tts: $(basename "$model") threads=$threads provider=$provider（3 句 × 3 轮）"
    if LD_LIBRARY_PATH="$(dirname "$TTS_BIN"):$(dirname "$TTS_BIN")/bin:$(dirname "$TTS_BIN")/lib:${LD_LIBRARY_PATH:-}" \
       "$TTS_BIN" "$model" "$threads" "$provider" 3 > "$raw" 2>&1; then
        {
            echo "round,sentence,synth_s,audio_s,rtf"
            sed -n 's/.*第\([0-9]*\)轮 句\([0-9]*\) | 合成 \([0-9]*\)ms | 音频 \([0-9.]*\)s | RTF=\([0-9.]*\).*/\1,\2,\3,\4,\5/p' "$raw" \
                | awk -F, '{printf "%s,%s,%.3f,%.3f,%.3f\n", $1,$2,$3/1000,$4,$5}'
        } > "$f"
        grep '汇总' "$raw" || true
        log "tts: 完成 -> $f"
    else
        warn "tts: tts_bench 执行失败（见 tts_bench.log）"
    fi
}

# ==========================================================================
# asr 阶段：ASR RTF 复测（tools/asr_bench，配置与 src/ASR.cpp 一致，
# 固定 wav 输入可复现；dialog 阶段的 ASR 计时是真实口径，这里是基准口径）
# ==========================================================================
stage_asr() {
    find_binary; find_ini
    local f="$OUTDIR/asr_rtf.csv"
    local raw="$OUTDIR/asr_bench.log"

    if [ -z "$ASR_BIN" ]; then
        for c in ./asr_bench \
                 "$(dirname "$BIN")/asr_bench" \
                 "$(dirname "$BIN")/bin/asr_bench" \
                 "$SCRIPT_DIR/../build/asr_bench" \
                 "$SCRIPT_DIR/../build_riscv/asr_bench" \
                 "$SCRIPT_DIR/../build_vf2/asr_bench"; do
            [ -x "$c" ] && ASR_BIN="$c" && break
        done
    fi
    if [ -z "$ASR_BIN" ] || [ ! -x "$ASR_BIN" ]; then
        skip "asr: 找不到 asr_bench（cmake --build build_riscv --target asr_bench 后部署到 voice_bot 同目录，或用 --asr-bin 指定）"
        return 0
    fi

    local model
    model=$(ini_model asr)
    [ -n "$model" ] && model=$(resolve_model_path "$model")
    if [ -z "$model" ] || [ ! -d "$model" ]; then
        skip "asr: 找不到 ASR 模型目录（检查 ini [models] asr）"
        return 0
    fi

    local wav="$WAV"
    [ -z "$wav" ] && wav="$model/test_wavs/zh.wav"
    if [ ! -f "$wav" ]; then
        skip "asr: 找不到测试音频 $wav（用 --wav 指定 16kHz wav）"
        return 0
    fi

    local threads provider
    threads=$(awk '/^\[asr\]/,/^\[/' "$INI" 2>/dev/null | sed -n 's/^threads[[:space:]]*=[[:space:]]*//p' | head -1)
    provider=$(awk '/^\[asr\]/,/^\[/' "$INI" 2>/dev/null | sed -n 's/^provider[[:space:]]*=[[:space:]]*//p' | head -1)
    threads=${threads:-4}; provider=${provider:-cpu}

    log "asr: $(basename "$model") threads=$threads provider=$provider wav=$(basename "$wav")（3 轮）"
    if LD_LIBRARY_PATH="$(dirname "$ASR_BIN"):$(dirname "$ASR_BIN")/bin:$(dirname "$ASR_BIN")/lib:${LD_LIBRARY_PATH:-}" \
       "$ASR_BIN" "$model" "$threads" "$provider" 3 "$wav" > "$raw" 2>&1; then
        {
            echo "round,decode_s,audio_s,rtf"
            sed -n 's/.*第\([0-9]*\)轮 | 识别 \([0-9]*\)ms | 音频 \([0-9.]*\)s | RTF=\([0-9.]*\).*/\1,\2,\3,\4/p' "$raw" \
                | awk -F, '{printf "%s,%.3f,%.3f,%.3f\n", $1,$2/1000,$3,$4}'
        } > "$f"
        grep '汇总' "$raw" || true
        grep -m1 '文本=' "$raw" | sed 's/^.*| 文本=/识别文本核对: /' || true
        log "asr: 完成 -> $f"
    else
        warn "asr: asr_bench 执行失败（见 asr_bench.log）"
    fi
}

# ==========================================================================
# dialog 阶段：真实对话分段计时
#
# stdout 标记（src/main.cpp）：
#   " [ASR] Transcribing Xs..."   ASR 开始（含音频时长，flush，无换行）
#   "\r[You]: ..."                ASR 完成（无效问句带 "（太短，忽略）"）
#   "[AI]: "                      LLM 生成开始（flush，token 逐个随行输出）
#   "\033[0m\n"                   一轮生成结束（无条件复位 ANSI）
# 各标记写块时间戳化后：ASR 耗时 / RTF、ASR→LLM 间隙、首 token 延迟
# (TTFT≈prefill+首个 decode+sample)、整轮生成时长均可外部还原。
# ==========================================================================

# python3 捕获引擎（script 不可用时的备选）：逐读块记录 (时间, 字节数)
write_py_capture() {
    cat > "$OUTDIR/py_capture.py" <<'PYEOF'
import os, subprocess, sys, time
raw_path, blocks_path = sys.argv[1], sys.argv[2]
cmd = sys.argv[3:]
t0 = time.monotonic()
p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, bufsize=0)
with open(raw_path, "wb") as raw, open(blocks_path, "w") as bl:
    fd = p.stdout.fileno()
    last = t0
    while True:
        b = os.read(fd, 65536)
        if not b:
            break
        now = time.monotonic()
        # 与 script -T 的 timing 文件同口径：每块记录"距上一块的间隔秒数"
        bl.write("%.6f %d\n" % (now - last, len(b)))
        bl.flush()
        last = now
        raw.write(b)
        raw.flush()
        os.write(1, b)
p.wait()
sys.exit(p.returncode if p.returncode is not None else 0)
PYEOF
}

stage_dialog() {
    find_binary; find_ini
    local raw="$OUTDIR/dialog_raw.txt"
    local blocks="$OUTDIR/dialog_blocks.tsv"
    local events="$OUTDIR/dialog_events.tsv"
    local csv="$OUTDIR/dialog_timing.csv"

    local cmd=("$BIN")
    [ -n "$INI" ] && cmd+=(--config "$INI")
    echo "${cmd[*]}" > "$OUTDIR/command.txt"

    # ---- 选择捕获引擎（COLLECT_ENGINE 可强制覆盖，用于 script 异常的环境）----
    local engine="${COLLECT_ENGINE:-}"
    if [ -z "$engine" ]; then
        if command -v script >/dev/null; then engine="script"
        elif command -v python3 >/dev/null; then engine="python3"
        else
            echo "错误: 需要 script(util-linux) 或 python3 之一来做写块时间戳捕获" >&2
            exit 1
        fi
    fi
    log "dialog: 捕获引擎=$engine"

    # ---- 后台启动资源监测（复用 monitor_res.sh）----
    local monpid=""
    if [ -f "$SCRIPT_DIR/monitor_res.sh" ]; then
        ( sleep 3; exec bash "$SCRIPT_DIR/monitor_res.sh" -i 1 -o "$OUTDIR" ) \
            > "$OUTDIR/monitor.log" 2>&1 &
        monpid=$!
        log "dialog: 资源监测已挂后台（monitor_res.sh）"
    else
        warn "dialog: 未找到 $SCRIPT_DIR/monitor_res.sh，跳过资源监测"
    fi

    echo
    echo "==================================================================="
    echo " 请进行 3-5 轮真实对话（覆盖短问/长问），结束按 ESC 退出。"
    echo " 建议同时用秒表/录像测首响延迟（说完 → 首字出声），稍后录入。"
    echo "==================================================================="
    echo

    if [ "$engine" = "script" ]; then
        local cstr="${cmd[*]} 2>&1"
        # 有控制终端则接管按键（ESC 退出）；/dev/tty 设备节点永远存在，
        # 必须用子 Shell 试开来判断（无 tty 的 CI/测试环境直接继承 stdin）
        if ( : </dev/tty ) 2>/dev/null; then
            script -q -T "$blocks" -c "$cstr" "$raw" </dev/tty || true
        else
            script -q -T "$blocks" -c "$cstr" "$raw" || true
        fi
    else
        write_py_capture
        python3 "$OUTDIR/py_capture.py" "$raw" "$blocks" "${cmd[@]}" || true
    fi

    # ---- 停监测（注意：后台任务继承 SIGINT=IGNORE，必须用 TERM 触发其 trap）----
    if [ -n "$monpid" ]; then
        kill -TERM "$monpid" 2>/dev/null
        wait "$monpid" 2>/dev/null
    fi

    [ -s "$raw" ] || { warn "dialog: 无输出记录（voice_bot 未正常运行？）"; return 0; }

    # ---- script 的 typescript 可能带 "Script started/done" 头尾行（-q 只抑终端
    # 提示不抑文件头），它们不在 timing 字节流里，必须剥掉否则偏移整体错位 ----
    if head -1 "$raw" | grep -q '^Script started'; then
        hlen=$(head -1 "$raw" | wc -c)          # 含换行符的字节数
        tail -c +$((hlen + 1)) "$raw" > "$raw.tmp" && mv "$raw.tmp" "$raw"
    fi
    if tail -1 "$raw" | grep -q '^Script done'; then
        tlen=$(tail -1 "$raw" | wc -c)
        sz=$(wc -c < "$raw")
        if ! truncate -s $((sz - tlen)) "$raw" 2>/dev/null; then
            dd if="$raw" of="$raw.tmp" bs=1 count=$((sz - tlen)) 2>/dev/null \
                && mv "$raw.tmp" "$raw"
        fi
    fi

    # ---- 提取标记事件（字节偏移 → 类型）----
    # 类型: A=ASR开始(extra=音频秒) Y=ASR完成(extra=1为忽略) G=LLM开始 D=生成结束
    : > "$events"
    local off txt dur
    while IFS= read -r line; do
        off="${line%%:*}"
        txt="${line#*:}"
        dur=$(echo "$txt" | sed -n 's/.*Transcribing \([0-9.]*\)s.*/\1/p')
        printf '%s\tA\t%s\n' "$off" "$dur" >> "$events"
    done < <(LC_ALL=C grep -abo '\[ASR\] Transcribing [0-9.]*s' "$raw")

    while IFS= read -r line; do
        off="${line%%:*}"
        # 取标记到行尾判断是否为"太短，忽略"（窗口必须截断在行尾，
        # 否则会吞到下一轮的内容造成误判；[You] 行以 \n 结束，pty 下为 \r\n）
        if dd if="$raw" bs=1 skip="$off" count=600 2>/dev/null \
            | tr '\r' '\n' | head -1 | LC_ALL=C grep -q '太短'; then
            printf '%s\tY\t1\n' "$off" >> "$events"
        else
            printf '%s\tY\t0\n' "$off" >> "$events"
        fi
    done < <(LC_ALL=C grep -abo '\[You\]: ' "$raw")

    while IFS= read -r line; do
        printf '%s\tG\t\n' "${line%%:*}" >> "$events"
    done < <(LC_ALL=C grep -abo '\[AI\]: ' "$raw")

    while IFS= read -r line; do
        printf '%s\tD\t\n' "${line%%:*}" >> "$events"
    done < <(LC_ALL=C grep -abo "$(printf '\033')\[0m" "$raw")

    # llama.cpp 的 LLAMA_LOG_DEBUG("set_abort_callback: call") 会在 "[AI]: " 后、
    # prefill 前独占一个写块，不剔除会被误认为首 token（TTFT≈0）
    while IFS= read -r line; do
        printf '%s\tN\t\n' "${line%%:*}" >> "$events"
    done < <(LC_ALL=C grep -abo 'set_abort_callback' "$raw")

    # ---- 配对解析：偏移 → 写块时间戳 → 分段耗时 ----
    # mawk 兼容：不用 length(数组)/gettimeofday；
    # 计数器必须 BEGIN 显式初始化——awk 中未初始化变量做数组下标是空串键而非 0
    # pairs 副产物：每轮回复文本的字节区间（[AI]: 结束 → ESC[0m 开始），供数回复字数
    local pairs="$OUTDIR/.dialog_pairs_$$.tsv"
    : > "$pairs"
    sort -n -k1,1 "$events" | awk -v pairs="$pairs" '
    BEGIN { nb=0; ne=0; c=0; ta=0; bi=0; round=0; pending=0 }
    NR==FNR {
        if ($1 !~ /^[0-9.]/) next          # 跳过非数据行（防御）
        ta+=$1                             # 输入为块间隔（script -T 口径）→ 累计成绝对时间
        t[nb]=ta; len[nb]=$2; cum[nb]=c; c+=$2; nb++; next
    }
    { off[ne]=$1; ty[ne]=$2; ex[ne]=$3; ne++ }
    END {
        if (nb==0 || ne==0) { print "round,audio_s,asr_s,asr_rtf,asr_to_ai_s,ttft_s,gen_s,ignored"; exit }
        bi=0; round=0; pending=0
        for (e=0; e<ne; e++) if (ty[e]=="N") noff[off[e]]=1   # 日志噪声写块
        print "round,audio_s,asr_s,asr_rtf,asr_to_ai_s,ttft_s,gen_s,ignored"
        for (e=0; e<ne; e++) {
            o=off[e]
            while (bi<nb && o>=cum[bi]+len[bi]) bi++
            if (bi>=nb) bi=nb-1
            tm=t[bi]
            if (ty[e]=="N") {                                  # 噪声块只供 TTFT 跳过
            } else if (ty[e]=="A") {
                ta=tm; audio=ex[e]; pending=1; tyou=-1; tg=-1; ttft=-1
            } else if (ty[e]=="Y" && pending) {
                tyou=tm; asr=tyou-ta; rtf=(audio+0>0)?asr/audio:-1
                if (ex[e]+0==1) {                       # 太短忽略：ASR 仍计时
                    round++
                    printf "%d,%.2f,%.3f,%.3f,,,,1\n", round,audio,asr,rtf
                    pending=0
                }
            } else if (ty[e]=="G" && pending && tyou>=0) {
                tg=tm; a2i=tg-tyou; goff=o
                j=bi                                    # 首个起始于 "[AI]: " 之后的非噪声写块 = 首 token
                while (j<nb && (cum[j]<o+6 || (cum[j] in noff))) j++
                if (j<nb) ttft=t[j]-tg
            } else if (ty[e]=="D" && pending && tg>=0) {
                gen=tm-tg; round++
                printf "%d,%.2f,%.3f,%.3f,%.3f,%s,%.3f,0\n", round,audio,asr,rtf,a2i, \
                    (ttft>=0?sprintf("%.3f",ttft):""), gen
                printf "%d\t%d\t%d\n", round, goff+6, o >> pairs
                pending=0
            }
        }
        if (pending && tg>=0) {                          # 末尾被 ESC 打断的一轮
            round++
            printf "%d,%.2f,%.3f,%.3f,%.3f,%s,,0\n", round,audio,asr,rtf,a2i, \
                (ttft>=0?sprintf("%.3f",ttft):"")
        }
    }' "$blocks" - > "$csv"

    # ---- 回复字数（UTF-8 码点）：数 [AI]: → ESC[0m 区间文本，得应用级字/秒 ----
    local utf8_locale=""
    for lc in C.UTF-8 en_US.UTF-8 zh_CN.UTF-8; do
        if LC_ALL=$lc locale charmap 2>/dev/null | grep -qi 'utf-8\|utf8'; then
            utf8_locale="$lc"; break
        fi
    done
    if [ -n "$utf8_locale" ] && [ -s "$pairs" ]; then
        local pstart pend nch
        while IFS=$'\t' read -r prd pstart pend; do
            nch=$(dd if="$raw" bs=1 skip="$pstart" count=$((pend - pstart)) 2>/dev/null \
                  | tr -d '\r\n' | LC_ALL="$utf8_locale" wc -m)
            printf '%s,%s\n' "$prd" "$nch"
        done < "$pairs" | awk -F, 'NR==FNR { ch[$1]=$2; next }
            FNR==1 { print $0",resp_chars,chars_per_s"; next }
            {
                c=ch[$1]; cps=(c!="" && $7!="") ? sprintf("%.2f", c/$7) : ""
                printf "%s,%s,%s\n", $0, c, cps
            }' - "$csv" > "$csv.tmp" && mv "$csv.tmp" "$csv"
    else
        [ -z "$utf8_locale" ] && warn "dialog: 无 UTF-8 locale，跳过回复字数统计"
        awk -F, 'FNR==1 { print $0",resp_chars,chars_per_s"; next } { print $0",," }' \
            "$csv" > "$csv.tmp" && mv "$csv.tmp" "$csv"
    fi
    rm -f "$pairs"

    log "dialog: 分段计时 -> $csv"
    echo
    echo "---- 逐轮分段耗时 ----"
    column -t -s',' "$csv" 2>/dev/null || cat "$csv"

    # ---- 有效轮均值 ----
    awk -F, 'NR>1 && $8==0 {
        n++; asr+=$3; rtf+=$4; a2i+=$5; if($6!=""){tt+=$6;ntt++} if($7!=""){g+=$7;ng++}
        if($10!=""){cps+=$10;nc++}
    } END {
        if (n>0) {
            printf "\n有效轮数: %d | ASR: 均值 %.2fs (RTF %.3f) | ASR→AI: %.2fs", n, asr/n, rtf/n, a2i/n
            if (ntt>0) printf " | TTFT: %.2fs", tt/ntt
            if (ng>0)  printf " | 生成: %.2fs", g/ng
            if (nc>0)  printf " | 生成速度: %.1f 字/s", cps/nc
            printf "\n"
        } else print "\n（无完整对话轮次）"
    }' "$csv"

    # ---- 秒表首响手动录入（defense-qa §0 口径：人工秒表/录像）----
    local fr="$OUTDIR/first_response_manual.csv"
    echo "idx,value_s" > "$fr"
    echo
    echo "可选：录入秒表实测首响延迟（用户说完 → 首字出声，单位秒）。"
    echo "每次一个数值，直接回车结束。"
    local i=1 v
    while true; do
        printf "  第 %d 次（秒，回车结束）: " "$i"
        # 优先从控制终端读，无 tty 环境（CI/测试）退回 stdin（读到 EOF 即结束）
        if ( : </dev/tty ) 2>/dev/null; then IFS= read -r v </dev/tty || break
        else IFS= read -r v || break; fi
        [ -z "$v" ] && break
        case "$v" in
            *[!0-9.]*) echo "    非数字，跳过"; continue;;
        esac
        echo "$i,$v" >> "$fr"
        i=$((i+1))
    done
    if [ "$i" -gt 1 ]; then
        awk -F, 'NR>1 {v[NR-1]=$2; s+=$2; if(NR==2||$2<min)min=$2; if($2>max)max=$2; n++}
        END { m=s/n; for(i=1;i<=n;i++) d+=(v[i]-m)^2
              printf "首响手动测量: n=%d 均值=%.2fs 最小=%.2fs 最大=%.2fs 标准差=%.2fs\n", n, m, min, max, sqrt(d/n) }' "$fr"
    else
        rm -f "$fr"
        echo "（未录入首响手动测量）"
    fi
}

# ==========================================================================
# report 阶段：汇总
# ==========================================================================
stage_report() {
    local md="$OUTDIR/report.md"
    local sum="$OUTDIR/summary.csv"
    log "report: 汇总 $OUTDIR -> report.md / summary.csv"

    # ---- 从各产物提取数值（缺文件则留空）----
    local f_env="$OUTDIR/env_snapshot.txt"
    local f_ime="$OUTDIR/ime_check.txt"
    local f_bench="$OUTDIR/bench_baseline.csv"
    local f_tts="$OUTDIR/tts_rtf.csv"
    local f_asr="$OUTDIR/asr_rtf.csv"
    local f_dlg="$OUTDIR/dialog_timing.csv"
    local f_fr="$OUTDIR/first_response_manual.csv"

    env_arch=""; env_host=""; env_ncores=""; env_sha=""
    if [ -f "$f_env" ]; then
        env_arch=$(sed -n 's/^== 主机: .*arch: \([^ |]*\).*/\1/p' "$f_env" | head -1)
        env_host=$(sed -n 's/^== 主机: \([^ |]*\).*/\1/p' "$f_env" | head -1)
        env_ncores=$(sed -n 's/^== 主机: .*ncores: \([0-9]*\).*/\1/p' "$f_env" | head -1)
        env_sha=$(sed -n 's/^sha256: \([0-9a-f]*\).*/\1/p' "$f_env" | head -1)
    fi

    ime_verdict="未测"; vmadot=""
    if [ -f "$f_ime" ]; then
        ime_verdict=$(grep -m1 'VERDICT' "$f_ime" | sed 's/^VERDICT: //')
        vmadot=$(sed -n 's/^vmadot 指令命中数: //p' "$f_ime" | head -1)
    fi

    # llama-bench CSV（首列 preset）→ 每个预设一行 "preset: pp512@4t=.. tg128@8t=.."
    bench_txt=""
    if [ -f "$f_bench" ] && [ "$(wc -l < "$f_bench")" -gt 1 ]; then
        bench_txt=$(awk -F, '
        { gsub(/"/, "") }                  # llama-bench CSV 所有字段带引号，先剥掉
        NR==1 {
            for (i=1;i<=NF;i++) {
                if ($i=="n_threads") ct=i
                if ($i=="n_prompt")  cp=i
                if ($i=="n_gen")     cg=i
                if ($i=="avg_ts")    cv=i
            }
            next
        }
        ct && cp && cg && cv {
            p=$1
            kind=($cp+0>0)?"pp"$cp:"tg"$cg
            val[p]=val[p] sprintf("%s@%st=%.2f ", kind, $ct, $cv)
            if (!(p in seen)) { seen[p]=1; order[++np]=p }
        }
        END {
            for (i=1;i<=np;i++) printf "%s%s: %s", (i>1?"；":""), order[i], val[order[i]]
        }' "$f_bench")
    fi

    tts_txt=""
    if [ -f "$f_tts" ] && [ "$(wc -l < "$f_tts")" -gt 1 ]; then
        tts_txt=$(awk -F, 'NR>1 { s+=$5; if(NR==2||$5<min)min=$5; if($5>max)max=$5; n++ }
        END { if (n>0) printf "n=%d, RTF均值 %.3f, 最小 %.3f, 最大 %.3f", n, s/n, min, max }' "$f_tts")
    fi

    asr_txt=""
    if [ -f "$f_asr" ] && [ "$(wc -l < "$f_asr")" -gt 1 ]; then
        asr_txt=$(awk -F, 'NR>1 { s+=$4; if(NR==2||$4<min)min=$4; if($4>max)max=$4; n++ }
        END { if (n>0) printf "n=%d, RTF均值 %.3f, 最小 %.3f, 最大 %.3f", n, s/n, min, max }' "$f_asr")
    fi

    dlg_txt=""
    if [ -f "$f_dlg" ]; then
        dlg_txt=$(awk -F, 'NR>1 && $8==0 {
            n++; asr+=$3; rtf+=$4; a2i+=$5; if($6!=""){tt+=$6;ntt++} if($7!=""){g+=$7;ng++}
            if($10!=""){cps+=$10;nc++}
        } END {
            if (n>0) {
                printf "n=%d, ASR %.2fs/RTF %.3f, ASR→AI %.2fs", n, asr/n, rtf/n, a2i/n
                if (ntt>0) printf ", TTFT %.2fs", tt/ntt
                if (ng>0)  printf ", 生成 %.2fs", g/ng
                if (nc>0)  printf ", 生成速度 %.1f 字/s", cps/nc
            }
        }' "$f_dlg")
    fi

    fr_txt=""
    if [ -f "$f_fr" ] && [ "$(wc -l < "$f_fr")" -gt 1 ]; then
        fr_txt=$(awk -F, 'NR>1 {v[NR-1]=$2; s+=$2; if(NR==2||$2<min)min=$2; if($2>max)max=$2; n++}
        END { m=s/n; for(i=1;i<=n;i++) d+=(v[i]-m)^2
              printf "n=%d, 均值 %.2fs, 最小 %.2fs, 最大 %.2fs, 标准差 %.2fs", n, m, min, max, sqrt(d/n) }' "$f_fr")
    fi

    # ---- summary.csv ----
    {
        echo "metric,value,unit,source"
        echo "arch,${env_arch:-?},,env_snapshot.txt"
        echo "ncores,${env_ncores:-?},,env_snapshot.txt"
        echo "binary_sha256,${env_sha:-?},,env_snapshot.txt"
        [ -n "$vmadot" ] && echo "ime_vmadot_count,$vmadot,instructions,ime_check.txt"
        echo "ime_verdict,\"${ime_verdict}\",,ime_check.txt"
        [ -n "$bench_txt" ] && echo "llama_bench,\"$bench_txt\",tok/s,bench_baseline.csv"
        [ -n "$tts_txt" ] && echo "tts_rtf,\"$tts_txt\",ratio,tts_rtf.csv"
        [ -n "$asr_txt" ] && echo "asr_rtf,\"$asr_txt\",ratio,asr_rtf.csv"
        [ -n "$dlg_txt" ] && echo "dialog_timing,\"$dlg_txt\",s,dialog_timing.csv"
        [ -n "$fr_txt" ] && echo "first_response_manual,\"$fr_txt\",s,first_response_manual.csv"
    } > "$sum"

    # ---- report.md ----
    {
        echo "# 答辩指标采集报告"
        echo
        echo "- 采集时间: $(date '+%Y-%m-%d %H:%M:%S')"
        echo "- 主机/架构: ${env_host:-?} / ${env_arch:-?}（${env_ncores:-?} 核）"
        echo "- 二进制 sha256: \`${env_sha:-?}\`"
        echo "- 运行命令: \`$(cat "$OUTDIR/command.txt" 2>/dev/null || echo '（未记录）')\`"
        echo "- 配置快照: \`config_snapshot.ini\`"
        echo
        echo "> 口径决策（2026-09-29）：本报告所有数字均为答辩前在**最终交付二进制、"
        echo "> 最终配置**上亲自复测，可复现。changelog 中的优化期历史数字为早期 AI 会话"
        echo "> 所测、未经答辩人复现，**一律不作答辩引用**；优化贡献叙事用 bench --ab"
        echo "> 开关阶梯（同板同模型单变量复测）代替。"
        echo
        echo "## 1. 本次复测汇总"
        echo
        echo "| 指标 | 数值 | 口径 / 来源 |"
        echo "|------|------|-------------|"
        echo "| IME 生效验证 | ${ime_verdict} | objdump vmadot=${vmadot:-未测}，ime_check.txt |"
        if [ -n "$bench_txt" ]; then
            echo "| 裸模型基线（tok/s） | ${bench_txt} | llama-bench pp512/tg128，bench_baseline.csv |"
        else
            echo "| 裸模型基线（tok/s） | 未采集 | llama-bench 不可用或未跑 bench 阶段 |"
        fi
        if [ -n "$tts_txt" ]; then
            echo "| TTS RTF | ${tts_txt} | tts_bench 3 句×3 轮，配置同 src/TTS.cpp，tts_rtf.csv |"
        else
            echo "| TTS RTF | 未采集 | 未跑 tts 阶段（构建 tools/tts_bench 后复测） |"
        fi
        if [ -n "$asr_txt" ]; then
            echo "| ASR RTF（基准口径） | ${asr_txt} | asr_bench 固定 zh.wav×3 轮，配置同 src/ASR.cpp，asr_rtf.csv |"
        else
            echo "| ASR RTF（基准口径） | 未采集 | 未跑 asr 阶段（构建 tools/asr_bench 后复测） |"
        fi
        if [ -n "$dlg_txt" ]; then
            echo "| 对话分段耗时（均值） | ${dlg_txt} | stdout 写块时间戳外部还原，dialog_timing.csv |"
        else
            echo "| 对话分段耗时 | 未采集 | 未跑 dialog 阶段或无完整轮次 |"
        fi
        if [ -n "$fr_txt" ]; then
            echo "| 首响延迟（手动） | ${fr_txt} | 秒表：说完→首字出声，first_response_manual.csv |"
        else
            echo "| 首响延迟（手动） | 未录入 | 建议补测：真实对话秒表 5 次取均值 |"
        fi
        echo
        echo "指标说明：ASR RTF=识别耗时/音频时长（<1 实时）；TTFT≈prefill+首个 decode+sample"
        echo "（首 token 写块时间，应用级口径，含采样链）；生成速度=回复 UTF-8 字数/整轮生成时长"
        echo "（应用级口径，对应裸 bench 的 tg 值，gap 即应用层开销）；TTS RTF=合成耗时/音频时长。"
        echo
        echo "## 2. 复测方法与可复现性"
        echo
        echo "- 每个数字都能用同目录产物复算：dialog_timing.csv（逐轮原始值）、"
        echo "  bench_baseline.csv（llama-bench 原生行）、tts_rtf.csv（逐句原始值）、"
        echo "  asr_rtf.csv（固定音频逐轮原始值，asr_bench.log 附识别文本供核对）。"
        echo "- 优化开关贡献（如 PPT 需要\"优化前→后\"阶梯）：用 \`--ab\` 复测，预设为"
        echo "  f16+noFA → q8KV+noFA → q8KV+FA（最终配置），同板同模型单变量，含义直接。"
        echo "- 绑核/亲和反例如需数字：改 ini 单变量后重跑 dialog/bench 对照即可。"
        echo "- 模型 A/B（0.8B vs 1.7B）如需复测：\`-m <旧模型.gguf>\` 分别跑 bench 对比。"
        echo "- 首响延迟为人工秒表口径（defense-qa §0 规定），建议答辩前录 5 次以上。"
        echo
        echo "## 3. 资源占用"
        echo
    } > "$md"

    # 资源报告：优先 analyze_res.py，否则只给路径
    res_csv=$(ls -t "$OUTDIR"/res_*.csv 2>/dev/null | head -1)
    if [ -n "$res_csv" ]; then
        if command -v python3 >/dev/null && [ -f "$SCRIPT_DIR/analyze_res.py" ]; then
            echo '```' >> "$md"
            python3 "$SCRIPT_DIR/analyze_res.py" "$res_csv" >> "$md" 2>&1
            echo '```' >> "$md"
        else
            echo "监测数据: \`$(basename "$res_csv")\`（回开发机用 analyze_res.py 出报告）" >> "$md"
        fi
    else
        echo "（无 res_*.csv，dialog 阶段未挂监测或未运行）" >> "$md"
    fi

    {
        echo
        echo "## 4. 产物清单"
        echo
        echo '```'
        ls -la "$OUTDIR"
        echo '```'
        echo
        echo "## 5. PPT 引用提醒"
        echo
        echo "- 每个数字标注口径（裸 bench vs 应用级；测量工具与文件），见 defense-qa §6。"
        echo "- 反例（绑核/logit bias/TTS EP）故事照讲，数字用单变量复测补齐（见第 2 节）。"
        echo "- 现场演示建议：ime_check.txt 的 VERDICT 截图 + 一段真实对话录像兜底。"
    } >> "$md"

    log "report: 完成"
    echo
    echo "==================== 报告预览 ===================="
    cat "$md"
}

# ==========================================================================
# 主流程
# ==========================================================================
case "$STAGE" in
    env)    stage_env;;
    ime)    stage_ime;;
    bench)  stage_bench;;
    tts)    stage_tts;;
    asr)    stage_asr;;
    dialog) stage_dialog;;
    report) stage_report;;
    all)
        stage_env
        stage_ime
        stage_bench
        stage_tts
        stage_asr
        stage_dialog
        stage_report
        ;;
esac

echo
log "全部输出在: $OUTDIR"
