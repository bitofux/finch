#!/usr/bin/env python3
"""用标注查询集评测 Finch 排名质量：hit@1、hit@3、hit@10 与 MRR。

按给定配置用 finch-indexer 建临时快照（保证建库与查询配置一致），
再经 finch-cli 本地模式查询。语料只读，临时快照用完即删。
"""

import argparse
import fnmatch
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parents[1]
BASE_URL = "https://docs.python.org/3/"


def rank_of(urls, want):
    """返回第一个命中目标的名次（从 1 起）；未命中返回 None。"""
    for index, url in enumerate(urls):
        path = unquote(url[len(BASE_URL):]) if url.startswith(BASE_URL) else url
        if path in want:
            return index + 1
    return None


def summarize(ranks):
    """由名次列表计算指标；None 表示未命中。"""
    n = len(ranks)
    if n == 0:
        raise ValueError("查询集为空")
    return {
        "hit@1": sum(1 for r in ranks if r == 1) / n,
        "hit@3": sum(1 for r in ranks if r and r <= 3) / n,
        "hit@10": sum(1 for r in ranks if r and r <= 10) / n,
        "mrr": sum(1 / r for r in ranks if r and r <= 10) / n,
    }


def run(command):
    result = subprocess.run([str(c) for c in command], capture_output=True, text=True, check=False)
    if result.returncode != 0:
        raise RuntimeError(f"{Path(str(command[0])).name} 退出 {result.returncode}: {result.stderr.strip()[:300]}")
    return result.stdout


def copy_corpus(source, target, excludes):
    """复制 .html/.txt 到 target，跳过相对路径匹配任一 excludes 的文件。"""
    for path in sorted(source.rglob("*")):
        relative = path.relative_to(source).as_posix()
        if path.suffix not in (".html", ".txt") or not path.is_file():
            continue
        if any(fnmatch.fnmatch(relative, pattern) for pattern in excludes):
            continue
        (target / relative).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, target / relative)


def evaluate(args, queries, user_dictionary, stopwords, excludes):
    dictionary = args.build_dir / "_deps/cppjieba-src/dict"
    tokenizer = ["--tokenizer", "cppjieba",
                 "--cppjieba-dictionary", dictionary / "jieba.dict.utf8",
                 "--cppjieba-model", dictionary / "hmm_model.utf8"]
    if user_dictionary:
        tokenizer += ["--cppjieba-user-dictionary", user_dictionary]
    for path in stopwords:
        tokenizer += ["--stopwords", path]

    with tempfile.TemporaryDirectory(prefix="finch-eval-") as temp:
        corpus = args.corpus
        if excludes:
            corpus = Path(temp) / "corpus"
            copy_corpus(args.corpus, corpus, excludes)
        snapshots = Path(temp) / "snapshots"
        snapshots.mkdir()
        built = run([args.build_dir / "finch-indexer", "--output", snapshots, "--version", "1",
                     "--build-version", "eval", "--input", corpus, "--base-url", BASE_URL, *tokenizer])
        documents = dict(line.split("=", 1) for line in built.splitlines() if "=" in line)
        rows = []
        for item in queries:
            output = run([args.build_dir / "finch-cli", "SEARCH", "--snapshot", snapshots,
                          "--version", "1", "--query", item["q"], "--top-k", "10", *tokenizer])
            urls = [hit["url"] for hit in json.loads(output)["results"]]
            rows.append({"q": item["q"], "rank": rank_of(urls, item["want"]),
                         "want": item["want"], "top": [unquote(u[len(BASE_URL):]) for u in urls[:3]]})
    return {"documents": int(documents.get("documents.kept", 0)),
            **summarize([row["rank"] for row in rows])}, rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--corpus", type=Path, required=True, help="Python 中文文档 HTML 目录")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build")
    parser.add_argument("--queries", type=Path, default=ROOT / "resources/python-eval-queries.json")
    parser.add_argument("--user-dictionary", type=Path)
    parser.add_argument("--stopwords", type=Path, action="append", default=[])
    parser.add_argument("--exclude", action="append", default=[], help="按相对路径通配排除，如 genindex*")
    parser.add_argument("--matrix", action="store_true", help="跑基线与逐项变体对照（忽略上面三项）")
    parser.add_argument("--json", type=Path, help="把指标与逐条明细写入此文件")
    args = parser.parse_args()
    args.build_dir = args.build_dir.resolve()
    args.corpus = args.corpus.resolve()

    queries = json.loads(args.queries.read_text(encoding="utf-8"))["queries"]
    missing = sorted({w for item in queries for w in item["want"] if not (args.corpus / w).is_file()})
    print(f"queries={len(queries)}  语料中不存在的标注目标={len(missing)} {missing if missing else ''}")

    if args.matrix:
        words = (ROOT / "resources/python-user-dict.utf8").resolve()
        stops = [(ROOT / "resources" / name).resolve() for name in ("stop_words_zh.txt", "stop_words_eng.txt")]
        index_pages = ["genindex*", "contents.html", "search.html", "py-modindex.html"]
        variants = [("基线", None, [], []), ("+停用词", None, stops, []),
                    ("+用户词典", words, [], []), ("+排除索引页", None, [], index_pages),
                    ("全部", words, stops, index_pages)]
    else:
        variants = [("当前配置", args.user_dictionary and args.user_dictionary.resolve(),
                     [p.resolve() for p in args.stopwords], args.exclude)]

    report = []
    print(f"{'配置':<8}\tdocs\thit@1\thit@3\thit@10\tMRR")
    for name, words, stops, excludes in variants:
        summary, rows = evaluate(args, queries, words, stops, excludes)
        report.append({"name": name, "summary": summary, "rows": rows})
        print(f"{name:<8}\t{summary['documents']}\t{summary['hit@1']:.3f}\t{summary['hit@3']:.3f}\t"
              f"{summary['hit@10']:.3f}\t{summary['mrr']:.3f}", flush=True)
    if args.json:
        args.json.write_text(json.dumps({"missing": missing, "variants": report}, ensure_ascii=False, indent=1),
                             encoding="utf-8")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, OSError, ValueError, KeyError) as error:
        print(f"评测失败：{error}", file=sys.stderr)
        sys.exit(1)
