# Finch

公司内部文档的版本化全文检索服务（C++17）。离线把 UTF-8 文本建成带版本号的快照，
在线服务加载快照、支持热切换；浏览器经 nginx 访问。

```
浏览器 → nginx ─┬─ /       搜索页
                ├─ /docs/  文档原文（静态文件）
                └─ /api/   finch-gateway（HTTP）→ finch-server（自定义 TCP 帧）
```

## 构建与测试

需要 CMake、支持 C++17 的编译器；首次配置会下载固定版本的依赖。

```sh
cmake -S . -B build
cmake --build build -j4
ctest --test-dir build --output-on-failure
```

默认 Release。可执行文件在 `build/`。

内存与并发检查用单独的构建目录（首次配置会重新下载依赖）：

```sh
F="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g"
cmake -S . -B build/asan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_FLAGS="$F" \
  -DCMAKE_C_FLAGS="$F" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build/asan -j4 && ctest --test-dir build/asan --output-on-failure
```

TSan 把三处 flags 换成 `-fsanitize=thread`（目录用 `build/tsan`）。若启动即报
`unexpected memory mapping`，用 `setarch $(uname -m) -R ctest --test-dir build/tsan` 运行。
ASan 下装载中文词典很慢，进程级测试在该构建中改用 english 分词。

## 运行

以下用中文分词。词典路径**必须是绝对路径**且不能是符号链接；分词器与停用词的设置，
建库和服务端必须一致。

```sh
DICT=$PWD/build/_deps/cppjieba-src/dict

# 1. 建库。--base-url 必填，须与 nginx 的 /docs/ 对应；HTML 与 TXT 都可作输入
mkdir -p /srv/finch/snapshots
build/finch-indexer --output /srv/finch/snapshots --version 1 --build-version v1 \
  --input /srv/finch/corpus --base-url http://<站点>/docs/ --tokenizer cppjieba \
  --cppjieba-dictionary $DICT/jieba.dict.utf8 --cppjieba-model $DICT/hmm_model.utf8

# 2. 检索服务
echo 1 > /srv/finch/VERSION
build/finch-server --snapshot /srv/finch/snapshots --version 1 --port 9000 \
  --tokenizer cppjieba --dictionary $DICT/jieba.dict.utf8 --model $DICT/hmm_model.utf8 \
  --version-file /srv/finch/VERSION --cache-capacity 1024

# 3. 网关（只监听回环地址）
build/finch-gateway --backend-port 9000 --port 8081
```

### 发布新版本（不停机）

用新的 `--version` 再建库，把版本号写入控制文件，然后 `kill -USR1 <finch-server 进程号>`。
加载失败或资源不相容时继续使用旧版本，原因记在服务日志。

### 部署 nginx

样例在 `deploy/nginx/finch.conf`，搜索页在 `deploy/web/index.html`。按文件头部说明修改目录与端口，
并让 nginx 的运行用户能读取页面和语料目录。样例里的认证与限流默认注释掉。

部署后检查：

```sh
python3 tools/smoke.py --url http://<站点> --query <语料里一定有的词> --expect-version 1
# 直连网关时加 --api-only
```

## HTTP 接口

| 请求 | 说明 |
|---|---|
| `GET /api/search?q=` | 可选 `mode=and\|or`、`top_k`、`summary_window`、`summary_context` |
| `GET /api/suggest?key=` | 可选 `top_k`、`normalize_key=true\|false` |
| `GET /api/info` | 当前快照版本与上限 |
| `GET /healthz` | 仅表示网关存活（样例 nginx 不对外代理） |

只支持 GET，一连接一请求。队列满返回 503，后端不可达 502，超时 504。

## 评测与压测

两者都需要自备语料；查询集按 Python 中文文档标注。

```sh
python3 tools/eval_search.py --corpus <Python 中文文档目录> --matrix
python3 tools/benchmark.py  --corpus <Python 中文文档目录>
```

在 Python 中文文档（约 740 篇）上，41 条查询：基线 MRR 0.586，排除索引页后 0.670。

4 核虚拟机、回环、发生器与服务同机时（只说明相对差异）：缓存关约 1700 QPS 饱和，
网关与直连几乎无差别；缓存开、41 个查询循环（几乎全命中）、并发 16 时，
长连接约 15400 QPS，经网关约 13700 QPS。

## 已知限制

- 网关每个请求新建一条后端连接。启用连接跟踪的主机上，持续约 1000 请求/秒会打满
  `nf_conntrack`，导致整机丢弃新连接。
- 等于 `--workers` 数量的空闲连接可占住网关最长一个读期限，需由 nginx 挡在前面。
- 网关没有认证与 HTTPS，对外访问控制由 nginx 负责。
- 排序为 TF-IDF 余弦相似度，目录页可能排在正文之前。
- 不做 PDF/Word 转换，需事先转成 UTF-8 文本。
