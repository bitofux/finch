#!/usr/bin/env python3
"""Finch 性能基准：直连 TCP（长连接/短连接）与经网关 HTTP，缓存关/开。

自行建库、启停 finch-server 与 finch-gateway；同机回环闭环负载，只说明相对差异。
"""

import argparse
import json
import os
import platform
import statistics
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MODES = [("tcp", "直连TCP·长连接"), ("tcp-new", "直连TCP·短连接"), ("http", "经网关HTTP·短连接")]


@contextmanager
def service(command, errors):
    """启动进程，读取 'PORT <n>'；退出时发 SIGTERM 并要求退出码 0。"""
    process = subprocess.Popen([str(c) for c in command], stdout=subprocess.PIPE, stderr=errors, text=True)
    try:
        line = process.stdout.readline()
        if not line.startswith("PORT "):
            raise RuntimeError(f"{Path(str(command[0])).name} 启动失败")
        yield process, int(line.split()[1])
        process.terminate()
        process.communicate(timeout=30)
        if process.returncode != 0:
            raise RuntimeError(f"{Path(str(command[0])).name} 退出码 {process.returncode}")
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()


def peak_rss_kib(pid):
    for line in Path(f"/proc/{pid}/status").read_text().splitlines():
        if line.startswith("VmHWM:"):
            return int(line.split()[1])
    return 0


def wait_for_conntrack(needed):
    """本机启用连接跟踪时，每个回环连接占一条记录并在关闭后保留约 120 秒；
    表满会丢弃整机的新连接。余量不足就等待，始终留出一半给其他程序。"""
    base = Path("/proc/sys/net/netfilter")
    try:
        limit = int((base / "nf_conntrack_max").read_text()) // 2
        if needed > limit:
            raise RuntimeError(f"--max-connections 过大：单窗口需 {needed} 条，上限 {limit}")
        waited = False
        while int((base / "nf_conntrack_count").read_text()) + needed > limit:
            if not waited:
                print("连接跟踪表余量不足，等待旧记录过期…", file=sys.stderr, flush=True)
                waited = True
            time.sleep(5)
    except FileNotFoundError:
        return


def aggregate(windows):
    """同一组合多轮取中位数；错误数求和。"""
    result = {key: statistics.median(w[key] for w in windows)
              for key in ("qps", "p50_us", "p95_us", "p99_us", "server_rss_kib")}
    result["qps_min"] = min(w["qps"] for w in windows)
    result["qps_max"] = max(w["qps"] for w in windows)
    result["window_s"] = statistics.median(w["seconds"] for w in windows)
    result["errors"] = sum(w["errors"] for w in windows)
    result["requests"] = sum(w["requests"] for w in windows)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--corpus", type=Path, required=True)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build")
    parser.add_argument("--queries", type=Path, default=ROOT / "resources/python-eval-queries.json")
    parser.add_argument("--seconds", type=float, default=5)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--concurrency", type=int, nargs="+", default=[1, 4, 16])
    parser.add_argument("--tokenizer", choices=("cppjieba", "english"), default="cppjieba",
                        help="english 只用于 ASan 冒烟：jieba 在该构建下装载要数分钟")
    parser.add_argument("--max-connections", type=int, default=20000,
                        help="短连接窗口的请求数上限")
    parser.add_argument("--json", type=Path, help="写入全部窗口原始结果")
    args = parser.parse_args()
    build = args.build_dir.resolve()
    dictionary = build / "_deps/cppjieba-src/dict"
    words, model = dictionary / "jieba.dict.utf8", dictionary / "hmm_model.utf8"

    with tempfile.TemporaryDirectory(prefix="finch-bench-") as temp:
        temp = Path(temp)
        snapshots = temp / "snapshots"
        snapshots.mkdir()
        subprocess.run([build / "finch-indexer", "--output", snapshots, "--version", "1", "--build-version", "bench",
                        "--input", args.corpus.resolve(), "--base-url", "http://h/docs/", "--tokenizer", args.tokenizer,
                        *(["--cppjieba-dictionary", words, "--cppjieba-model", model]
                          if args.tokenizer == "cppjieba" else [])],
                       check=True, stdout=subprocess.DEVNULL)
        query_file = temp / "queries.txt"
        query_file.write_text("".join(q["q"] + "\n" for q in json.loads(
            args.queries.read_text(encoding="utf-8"))["queries"]), encoding="utf-8")

        windows = []
        with open(temp / "errors.log", "w") as errors:
            for cache in ("off", "on"):
                for concurrency in args.concurrency:
                    for mode, _ in MODES:
                        for repeat in range(args.repeats):
                            server_command = [build / "finch-server", "--snapshot", snapshots, "--version", "1",
                                              "--tokenizer", args.tokenizer,
                                              *(["--dictionary", words, "--model", model]
                                                if args.tokenizer == "cppjieba" else []),
                                              "--log-level", "off"]
                            if cache == "on":
                                server_command += ["--cache-capacity", "1024", "--cache-bytes", "67108864"]
                            limit = 0 if mode == "tcp" else args.max_connections
                            # 经网关时每请求两条连接（客户端→网关、网关→后端），另加预热与余量
                            wait_for_conntrack(limit * (2 if mode == "http" else 1) + 1000)
                            with service(server_command, errors) as (server, port):
                                with service([build / "finch-gateway", "--backend-port", port,
                                              "--log-file", "/dev/null"], errors) as (_, gateway_port):
                                    output = subprocess.run(
                                        [str(c) for c in (build / "finch-loadgen", "--mode", mode, "--port",
                                                          gateway_port if mode == "http" else port,
                                                          "--reference-port", port, "--queries", query_file,
                                                          "--concurrency", concurrency, "--seconds", args.seconds,
                                                          "--max-requests", limit)],
                                        capture_output=True, text=True, timeout=args.seconds + 60)
                                    if output.returncode != 0:
                                        raise RuntimeError(f"loadgen 失败: {output.stderr.strip()}")
                                    window = json.loads(output.stdout)
                                    window.update(cache=cache, concurrency=concurrency, mode=mode, repeat=repeat,
                                                  server_rss_kib=peak_rss_kib(server.pid))
                                    windows.append(window)

    print(f"cpus={os.cpu_count()} kernel={platform.release()} seconds={args.seconds} repeats={args.repeats}")
    print(f"{'缓存':<4}{'并发':>4}  {'QPS':>8} {'QPS范围':>15} {'p50us':>7} {'p95us':>7} {'p99us':>7} {'错误':>4} {'RSS MiB':>7} {'窗口s':>5}  路径")
    for cache in ("off", "on"):
        for concurrency in args.concurrency:
            for mode, label in MODES:
                r = aggregate([w for w in windows
                               if (w["cache"], w["concurrency"], w["mode"]) == (cache, concurrency, mode)])
                spread = f"{r['qps_min']:.0f}-{r['qps_max']:.0f}"
                print(f"{cache:<6}{concurrency:>4}  {r['qps']:>8.0f} {spread:>15} {r['p50_us']:>7.0f} "
                      f"{r['p95_us']:>7.0f} {r['p99_us']:>7.0f} {r['errors']:>4} {r['server_rss_kib'] / 1024:>7.0f} {r['window_s']:>5.1f}  {label}")
    if args.json:
        args.json.write_text(json.dumps(windows, ensure_ascii=False, indent=1), encoding="utf-8")
    for w in windows:
        if w["errors"]:
            print(f"错误窗口 cache={w['cache']} c={w['concurrency']} {w['mode']} #{w['repeat']}: "
                  f"qps={w['qps']:.0f} {w['error_kinds']}")
    failed = sum(w["errors"] for w in windows) or any(w["requests"] == 0 for w in windows)
    return 1 if failed else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        print(f"基准失败：{error}", file=sys.stderr)
        sys.exit(1)
