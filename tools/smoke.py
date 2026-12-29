#!/usr/bin/env python3
"""部署后冒烟检查：版本信息、搜索、首页与结果链接。任一项失败退出 1。"""

import argparse
import json
import sys
import urllib.error
import urllib.parse
import urllib.request

# 不走 http_proxy 等环境代理：回环或内网地址经代理会得到假的 502
OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def fetch(url, timeout):
    """返回 (状态码, Content-Type, Body)；连接失败抛 OSError。"""
    try:
        with OPENER.open(url, timeout=timeout) as response:
            return response.status, response.headers.get("Content-Type", ""), response.read()
    except urllib.error.HTTPError as error:
        with error:
            return error.code, error.headers.get("Content-Type", ""), b""


def check(base, query, api_only=False, expect_version=None, timeout=10):
    """依次检查并返回说明列表；不通过时抛 RuntimeError。"""
    base = base.rstrip("/")
    done = []

    def get_json(path):
        status, _, body = fetch(base + path, timeout)
        if status != 200:
            raise RuntimeError(f"{path} 返回 {status}")
        return json.loads(body)

    if not api_only:
        status, content_type, _ = fetch(base + "/", timeout)
        if status != 200 or not content_type.startswith("text/html"):
            raise RuntimeError(f"首页返回 {status} {content_type}")
        done.append("首页")
    version = get_json("/api/info")["snapshot_version"]
    if expect_version is not None and version != expect_version:
        raise RuntimeError(f"快照版本为 {version}，期望 {expect_version}")
    done.append(f"快照版本 {version}")
    results = get_json("/api/search?" + urllib.parse.urlencode({"q": query}))["results"]
    if not results:
        raise RuntimeError(f"查询 {query!r} 没有结果")
    done.append(f"搜索 {len(results)} 条")
    if not api_only:
        url = results[0]["url"]
        status, _, body = fetch(url, timeout)
        if status != 200 or not body:
            raise RuntimeError(f"原文链接返回 {status}: {url}")
        done.append("原文链接")
    return done


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--url", required=True, help="站点地址，如 http://127.0.0.1:8080")
    parser.add_argument("--query", required=True, help="语料中一定能搜到的词")
    parser.add_argument("--api-only", action="store_true", help="直连网关时使用：跳过首页与原文链接")
    parser.add_argument("--expect-version", help="期望的快照版本")
    args = parser.parse_args()
    try:
        done = check(args.url, args.query, args.api_only, args.expect_version)
    except (RuntimeError, OSError, ValueError, KeyError) as error:
        print(f"冒烟失败：{error}", file=sys.stderr)
        return 1
    print("冒烟通过：" + "，".join(done))
    return 0


if __name__ == "__main__":
    sys.exit(main())
