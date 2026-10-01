#!/usr/bin/env python3
"""
资源占用报告生成器 — 分析 scripts/monitor_res.sh 输出的 CSV。

用法:
  python3 analyze_res.py <res_*.csv> [--top 10] [--threshold 80]

输出:
  1. 总体概览（采样数 / 时长 / 负载 / 内存 / 温度）
  2. 每核 CPU 占用（avg/max/超阈值时间占比）→ 判断是否核打满
  3. 每核频率（最低/最高/降频时间占比）→ 判断是否降频（散热/功耗墙）
  4. 线程 CPU 占用汇总（按线程名聚合）→ 判断谁在抢核
  5. 饱和窗口检测 → 找出压力集中时段
"""
import csv
import sys
import collections

def main():
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(1)
    path = sys.argv[1]
    top_n = 10
    threshold = 80.0
    args = sys.argv[2:]
    for i, a in enumerate(args):
        if a == "--top" and i + 1 < len(args):
            top_n = int(args[i + 1])
        if a == "--threshold" and i + 1 < len(args):
            threshold = float(args[i + 1])

    rows = []
    with open(path) as f:
        r = csv.reader(f)
        header = next(r)
        for line in r:
            rows.append(line)

    n = len(rows)
    if n == 0:
        print("CSV 无数据")
        sys.exit(1)

    ncores = sum(1 for h in header if h.startswith("core") and h.endswith("_pct"))
    ci = [i for i, h in enumerate(header) if h.startswith("core") and h.endswith("_pct")]
    fi = [i for i, h in enumerate(header) if h.startswith("freq") and h.endswith("_khz")]

    def fval(row, i):
        try:
            return float(row[i])
        except (ValueError, IndexError):
            return 0.0

    load = [fval(r, 1) for r in rows]
    rss = [fval(r, 4) for r in rows]
    temp = [fval(r, header.index("temp_max_mC")) / 1000.0 for r in rows]
    proc = [fval(r, 5) for r in rows]

    cores = []
    for i in range(ncores):
        vals = [fval(r, ci[i]) for r in rows]
        over = sum(1 for v in vals if v > threshold)
        cores.append((vals, over))
    freqs = []
    for i in range(ncores):
        vals = [fval(r, fi[i]) for r in rows]
        vals = [v for v in vals if v > 0]
        if not vals:
            freqs.append(None)
            continue
        fmax = max(vals)
        below = sum(1 for v in vals if v < fmax * 0.9)  # 低于峰值 90% 视为降频
        freqs.append((min(vals), fmax, below, len(vals)))

    # 线程聚合: tid:comm:pct;...
    thread_agg = collections.defaultdict(lambda: {"sum": 0.0, "max": 0.0, "cnt": 0, "nz": 0})
    ti = header.index("threads")
    for r in rows:
        for seg in r[ti].split(";"):
            if not seg or ":" not in seg:
                continue
            parts = seg.split(":")
            if len(parts) < 3:
                continue
            tid, comm, p = parts[0], parts[1], parts[2]
            pv = 0.0
            try:
                pv = float(p)
            except ValueError:
                continue
            a = thread_agg[comm]
            a["sum"] += pv
            a["cnt"] += 1
            if pv > a["max"]:
                a["max"] = pv
            if pv > 0.5:
                a["nz"] += 1

    # 饱和窗口: 任一 tick 中 ≥6 核 > threshold
    sat = 0
    for r in rows:
        busy = sum(1 for i in range(ncores) if fval(r, ci[i]) > threshold)
        if busy >= 6:
            sat += 1

    print(f"=== 资源占用报告: {path} ===")
    print(f"采样点数: {n} | 采样间隔约 1s")
    print(f"负载: avg={sum(load)/n:.2f} max={max(load):.2f}")
    print(f"内存: 已用峰值={(sum(rss)/n)/1024:.0f}MB avg, {(max(rss))/1024:.0f}MB peak (RSS)")
    print(f"温度: max={max(temp):.1f}C")
    print(f"voice_bot 进程 CPU: avg={sum(proc)/n:.0f}% max={max(proc):.0f}%")

    print("\n--- 每核 CPU 占用 ---")
    for i in range(ncores):
        vals, over = cores[i]
        avg = sum(vals) / n
        print(f"  core{i}: avg={avg:5.1f}%  max={max(vals):5.1f}%  超{threshold:.0f}%时间占比={over*100/n:5.1f}%")

    print("\n--- 每核频率 ---")
    for i in range(ncores):
        if freqs[i] is None:
            print(f"  core{i}: 无数据")
            continue
        fmin, fmax, below, cnt = freqs[i]
        print(f"  core{i}: min={fmin/1000000:.2f}GHz max={fmax/1000000:.2f}GHz  降频(<90%峰值)占比={below*100/cnt:5.1f}%")

    print(f"\n--- 线程 CPU 占用 Top{top_n}（按线程名聚合, 占比=该线程活跃采样比例）---")
    for comm, a in sorted(thread_agg.items(), key=lambda kv: -kv[1]["sum"])[:top_n]:
        avg = a["sum"] / n
        print(f"  {comm:16s} avg={avg:6.1f}%  max={a['max']:6.1f}%  活跃占比={a['nz']*100/n:5.1f}%")

    print(f"\n--- 饱和分析 ---")
    print(f"  采样中 ≥6 核超 {threshold:.0f}% 的时刻: {sat} 个 ({sat*100/n:.1f}%)")
    if sat * 100 / n > 20:
        print("  结论: 存在明显核心争抢/打满时段 → 值得做线程亲和 (P1)")
    elif max(temp) > 80:
        print("  结论: 温度偏高, 关注降频对推理速度的影响")
    else:
        print("  结论: 资源整体有余量, 瓶颈更可能在串行 latency（→ 投机解码 P2-a）")

if __name__ == "__main__":
    main()
