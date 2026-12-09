# tdd-mathcheck

契约驱动的需求台账、多后端验证驱动器与单二进制项目脚手架（核心工具为 `tddmathcheck`）。

每条需求挂到验证任务上，每条任务产出带输入与环境指纹的只读证据，门禁只接受被政策明确批准的指纹；CLI 查询与 Typst 规格文档读取同一份裁决投影（`.build/merged.json`）。

---

## 快速开始（单文件二进制开箱即用）

从 [GitHub Releases](https://github.com/Ebotian/tdd-mathcheck/releases) 下载静态链接二进制 `tddmathcheck-0.3.2-x86_64-linux`（无运行时依赖），直接初始化项目或零侵入纳管已有仓库：

```sh
chmod +x tddmathcheck-0.3.2-x86_64-linux
./tddmathcheck-0.3.2-x86_64-linux --version
./tddmathcheck-0.3.2-x86_64-linux init my-project
# 或零侵入纳管已有 Bun / pytest / Go / Cargo 仓库（生成 .tddmc/ 旁路）
./tddmathcheck-0.3.2-x86_64-linux adopt my-existing-repo
```

生成的项目直接把编排放在根目录，没有任何 `.md` 文档或多余外壳：

```text
my-project/
├── .gitignore       # 忽略 .build/ 与 /bin/
├── App.typ          # Typst 规格报告入口
├── Makefile         # 生命周期命令：check / verify / gate / scope / doc / clean
├── bin/tddmathcheck # 若 PATH 上未安装同 SHA-256 的 tddmathcheck，则自动内附一份
├── config/          # 需求目录、任务定义、清单、政策 profile、审批审计日志与后端适配器
├── lefthook.yml     # pre-commit -> make check；pre-push -> make verify
├── tddmathcheck.json # 工具版本约束
└── src/hello/       # 示例业务代码、规格切片与用例测试
```

生成的 [Makefile](template/Makefile) 会优先使用 `./bin/tddmathcheck`；当你把 `tddmathcheck` 安装到系统 `PATH` 并删掉 `./bin/` 后，会自动回退到全局 `tddmathcheck`。直接在根目录运行：

```sh
make            # 默认执行 check：五模块静态自洽性与主机能力检查
make verify     # 真跑已批准任务，产出 .build/evidence/run-*/report.json 与 .build/merged.json
make gate       # 复核最近一次运行的证据、指纹与输入文件是否仍然有效
make scope      # 导出受保护只读路径与可写业务路径边界
make doc        # 执行 verify 并编译 .build/specification.pdf
```

---

## `tddmathcheck` CLI 参考

`tddmathcheck` 无参运行或传入 `-h`/`--help` 会直接打印帮助；`--selftest`、`--version`、`help` 与 `init` 在任意目录均可运行，项目子命令支持 `-C <dir>` 并会自动向上查找最近的项目根目录。所有子命令默认输出纯 ASCII 文本，显式传入 `--json` 时输出结构化 JSON（含定宽错误码 `MCxxx`）。

| 命令 | 作用 |
|---|---|
| `tddmathcheck init [DIR] [--bare] [--bin\|--no-bin]` | 生成平铺项目骨架；`--bare` 仅生成最小 `.tddmc/` 旁路骨架，不碰根目录已有文件 |
| `tddmathcheck adopt [DIR] [--from ECO] [--bin\|--no-bin]` | 零侵入纳管已有 `bun`/`pytest`/`go`/`cargo` 项目，自动探测 glob/lockfile、按顶层 suite 起草矩阵并采集依赖 DAG |
| `tddmathcheck prime` | 打印面向 Flash Agent 的零样本协议卡片（`.tddmc/prime.txt`，不含越权治理命令） |
| `tddmathcheck brief PROFILE [--max-failures N] [--json]` | 输出基于 DAG 传递约简与根因折叠的紧凑 1D 上下文简报（自动刷新 `.tddmc/run/brief.txt`） |
| `tddmathcheck graph [--refresh] [--json] [--agent\|--verbose]` | 查看或只读重算项目依赖 DAG（Kahn 拓扑序、Tarjan 环检测、孤儿模块） |
| `tddmathcheck check [MODULE] [--strict] [--json] [--agent\|--verbose]` | 执行静态检查（`version` \| `registry` \| `tasks` \| `policies` \| `capability`）；`--strict` 将能力缺失或未引用任务视为阻塞 |
| `tddmathcheck verify PROFILE [--json] [--no-report] [--agent\|--verbose]` | 按拓扑序执行全部任务、产出只读证据、执行 `gate` 复核并更新 `merged.json` 与 `brief.txt`（`.tddmc/` 布局默认紧凑输出） |
| `tddmathcheck refresh PROFILE [--json] [--no-report] [--agent\|--verbose]` | 仅重跑过期任务（需设置 `TDDMATHCHECK_TOOLCHAIN_LOCK` 才允许复用成功缓存） |
| `tddmathcheck gate PROFILE [--json] [--agent\|--verbose]` | 复核最近一次运行证据；失效时输出细粒度原因 |
| `tddmathcheck report PROFILE [RC]` | 根据最近一次运行生成 `merged.json` |
| `tddmathcheck trace PROFILE [ID] [--json] [--agent\|--verbose]` | 双向追踪需求/任务的证据边及 DAG 最小依赖模块子图 |
| `tddmathcheck pins [TASK...] [--json]` | 打印任务的契约指纹（SHA-256；`subjects` glob 仅锁规则本身） |
| `tddmathcheck scope [PROFILE] [--json] [--agent\|--verbose]` | 导出受保护只读路径、`contract_globs`、`subject_globs` 与可写 `subjects` 路径 |
| `tddmathcheck enroll ID TITLE [TASK...]` | 向 `matrix.json` 添加需求（可同时绑定非 inventory 任务列） |
| `tddmathcheck draft TASK [--sync]` | 运行一次测试并更新清单（保留既有绑定；`--sync` 自动按顶层 suite 增量同步草案到 `matrix.json`） |
| `tddmathcheck retire ID` | 校验未被任何列/清单/必需列表绑定后，追加墓碑到 `config/retired.jsonl` 并从目录移除 |
| `tddmathcheck approve PROFILE [TASK...] --reason MSG` | 人工审阅 diff 后批准当前任务指纹与 `matrix.sha256`（默认要求交互式 TTY 确认，并追加审计记录到 `config/approvals.jsonl`；受控 CI 可设 `TDDMATHCHECK_APPROVE_NONINTERACTIVE=1`） |
| `tddmathcheck --selftest` | 运行内置一致性与模块隔离负向自检 |
| `tddmathcheck --version` / `-V` | 打印版本号与驱动器自身 SHA-256 |
| `tddmathcheck --help` / `-h` | 打印完整用法与退出码说明 |

**退出码**：`0` = 通过 / 正常；`1` = `check`、`verify` 或 `gate` 阻塞；`2` = 用法或配置错误；`3` = 内部 / I/O / 进程执行错误。

---

## 静态检查与运行时护栏

### 1. 五个平等的静态检查模块（`tddmathcheck check`）
- **`version`**：核对 `tddmathcheck.json` 的版本与当前二进制一致。
- **`registry`**：
  - 无 Git 时即校验所有 profile 对 `(matrix.file, matrix.retired)` 的声明一致、ID 合法且唯一、**`live ∩ retired == ∅`**、墓碑格式合法，以及 `config/approvals.jsonl` 审计日志格式合法。
  - 处于 Git 仓库且 `HEAD` 存在目录时（按 `git rev-parse --show-prefix` 隔离，兼容子目录与临时测试目录），校验 `retired.jsonl` 与 `approvals.jsonl` 历史行只增不改、`(HEAD_live ∪ HEAD_retired) ⊆ (cur_live ∪ cur_retired)`（允许同一次未提交工作区内连续 `enroll` / `retire` 批处理），并汇总 `drift vs HEAD`。
- **`tasks`**：校验任务定义、`declared_inputs`（禁止 `contracts` 与 `subjects` 重叠）、`params` 文件引用与 `cases` 必须声明 `config/adapters/cases.jq`；静态解析 `cases` 清单（`scope` 一致、case ID 唯一、绑定的需求均在 `live` 中且未绑定 `retired` ID）；未挂载到任何矩阵列或 profile 的任务归入 `unreferenced` 提示。
- **`policies`**：核对矩阵列与任务绑定方式一致、profile 中的任务 `pin` 与 `matrix.sha256` 均为已批准值（`MC301`/`MC302` 仅报告变更事实与人类复核要求，不提供自动绕过指令），以及 `matrix.required` 均在目录内。
- **`capability`**：检查声明工具是否存在于 `PATH`，并运行各后端自带的 `config/adapters/<backend>.probe`（返回 `probed-ok` / `probe-failed` / `present-unprobed` / `missing`）。

### 2. 运行时护栏与可观测性
- **暂存隔离与可执行位**：`observe()` 把声明的 `contracts`、`subjects` 与适配器复制进 `.build/evidence/run-XXXXXX/<task>/` 并保留 `+x` 权限后再执行；运行结束再次校验输入哈希，防止执行期间文件被篡改（`changed-during-run`）。
- **`cases` 适配器退出码语义**：[cases.sh](config/adapters/cases.sh) 直接执行具备可执行位的 `$entry`（否则 `sh "$entry"`）；只要标准输出产出可被 [cases.jq](config/adapters/cases.jq) 合法解析的报告（例如测试失败退出 `1` 但吐出完整 JSON），就按报告判为 `counterexample` / `inventory-mismatch` 等并直接打印失败 case ID 与 `message`；若进程崩溃且未产出有效报告，则透出退出码使驱动器记为 `tool-error`，并截取 `run.log` 尾部写入 `reason`。
- **证据只读封存**：每次 `verify` 写入任务产物与 `report.json` 后，自动将对应文件设为 `0444` 只读（目录保持可写以便 `make clean` 清理）。
- **细粒度过期归因**：`gate` 在发现过期或阻塞时，明确区分并输出具体原因（`subject changed`、`contract changed`、`adapter changed`、`tool changed`、`env changed`、`artifact missing/modified`、`contract pin changed` 或 `unapproved requirement catalog`）。

---

## 需求与验证的双向矩阵

`config/matrix.json` 维护需求目录与非 `cases` 列绑定；`cases` 列绑定独立清单（如 `config/inventories/hello.json`），支持单个 `spec_id` 或非空无重复的 `spec_ids`。观测用例与已批准清单按 `(id, requirements)` 比对，缺项报 `missing`、多项报 `extra`、重绑报 `rebound`。

对于内置测试后端（`junit`、`tap`、`go-test`、`cargo-test`），仅显式 `[REQ:ID]`（或 `[REQ:ID1,ID2]`）前缀标签与 JUnit `<property name="spec_id">` 会被识别为内联需求绑定；自然语言方括号（如 `[chart]`）与 pytest 参数化后缀（如 `[UTF-8]`）不会触发误绑。`adopt`、`draft` 与静态 `check tasks` 与 `verify` 保持一致的绑定校验语义，在 `approve` 前即可拦截 `MC207` 绑定冲突。

各 profile 的 `matrix.required` 决定门禁必须满足的需求行：
- 行状态：`supported`（全部关联边在范围内获支持）、`counterexample`、`partial-profile`、`outside-profile`、`uncovered`、`open`。
- 任务结论：`unsat` / `bounded` / `kernel-checked` / `tested`（正面证据）、`counterexample`、`inventory-mismatch`、`invalid-report`、`skipped`、`partial`、`vacuous` / `insufficient-bound` / `unknown`、`unavailable` / `timeout` / `tool-error` / `open-assumptions` / `changed-during-run`、`unapproved`。

---

## 从源码构建与本仓库七项示例义务

本仓库本身也是一个完整的 `tddmathcheck` 项目，演示了 C++ 实现、SMT-LIB 规格、CBMC 有界模型检查、Rocq 证明与 Bash 测试如何共享同一套需求矩阵。

### 依赖与构建
- **构建与本地验证依赖**：支持 C++23 的 `g++`（本仓库当前实测 `g++ (GCC) 16.2.1 20260810`，兼容 GCC 14+）、GNU Make、Bash、GNU `timeout`、`jq`。`third_party/nlohmann/json.hpp`（3.11.3）与 `src/sha256.hpp` 均已随源码内置，编译时通过 [tools/embed_template.sh](tools/embed_template.sh) 将平铺模板内嵌到二进制中，静态链接且跨路径可逐字节复现。
- **PDF 与完整形式化验证可选依赖**：`typst`（实测 `0.15.1`）、`z3`（实测 `4.16.0`）、`cbmc`（实测 `6.11.0`）、`rocq` / `rocqchk`（实测 `9.2`）。参考工具包校验和见 [notes/tools.sha256](notes/tools.sha256)，CBMC 变异实验反例记录见 [notes/mutant/](notes/mutant/)。

```sh
make                    # 构建 .build/tddmathcheck 并验证 local 策略（hello.behavior + codec.wire.vectors）
make lint               # 运行 clang-tidy、g++/clang++ -Werror 与 shellcheck 静态检查
make sanitize           # 使用 ASan + UBSan 运行内置自检
make check STRICT=1     # 五模块静态自洽性与全量能力检查
make selftest           # 运行内置自检
make test               # 运行原生回归测试（tests/regression.sh）与双向矩阵测试（tests/matrix.sh）
make test-adopt         # 运行 bare 与 bun/pytest/go/cargo 四语言零侵入 adopt 端到端测试
make test-context       # 运行 31 文件 / 80 用例上下文压缩与 DAG 根因折叠基准测试
make formal             # 在临时隔离副本中运行全部原生 + Z3/CBMC/Rocq 正负路径测试
make verify             # 运行 release 策略的全部 7 项义务
make scope              # 导出受保护只读边界与可写 subject 列表
make doc                # 编译 .build/specification.pdf
make archive            # 归档最近一次运行与 PDF 到 .build/archive/
make release            # 产出 .build/dist/tddmathcheck-<version>-<arch>-linux 及其 .sha256
make dist               # 通过 tddmathcheck init --bin 打出平铺即用发行包 .tar.gz 及其 .sha256
make install PREFIX=/usr/local
```

仓库钩子配置见 [lefthook.yml](lefthook.yml)（`pre-commit` 执行 `make check` 与 `make verify PROFILE=local`；`pre-push` 执行 `make verify PROFILE=release`）；Agent stop hook 见 [.agents/hooks/stop.sh](.agents/hooks/stop.sh)（连续 3 次本地验证失败后停止自动重试）。

### 七项示例义务

| ID | 后端 | 命题与验证边界 |
|---|---|---|
| `hello.behavior` | `cases` | 执行 `src/hello/hello.test.sh` 并按 `config/inventories/hello.json` 校验范围、清单完整性、ID 唯一性与绑定（`HELLO-01` 已覆盖，`HELLO-02` 保留为 `uncovered` 示例）。 |
| `reducer.frame.model` | `z3` | 对整数索引抽象数组验证完整替换与旁观模块保持；先查前提 `sat`，再查结论否定 `unsat`。 |
| `reducer.frame.cpp` | `cbmc` | 对生产头文件 `examples/reducer/reducer.hpp` 在 4 模块、每模块 8 位、展开边界 5 下验证 `target exact` 与 `other preserved` 及其可达性。 |
| `history.induction` | `rocq` | 参数化证明初始模拟关系与单步模拟蕴含任意有限合法历史的模拟关系（单步精化为显式定理前提）。 |
| `codec.roundtrip.model` | `rocq` | 对列表模型证明两个标记值与所有小于 256 的自然数载荷满足解码逆转编码。 |
| `codec.wire.cpp` | `cbmc` | 对生产头文件 `examples/codec/codec.hpp` 验证 2 字节消息往返、标记识别与 1 字节截断输入拒绝。 |
| `codec.wire.vectors` | `native` | 编译 `examples/codec/bridge.cpp` 并穷举检查全部 512 个合法报文的线序与往返。 |

### 接入自定义后端或任务
1. 在 `config/tasks/<task_id>.json` 声明 `id`、`backend`、`statement`、`scope`、`assumptions`、`contracts`、`subjects`、`params`、`tools`、`env`、`seconds`。
2. 在 `config/adapters/<backend>.sh` 与 `config/adapters/<backend>.probe` 实现执行适配器（从当前目录 `task.json` 读参数，结束时写单行 `verdict`）与主机能力探针。
3. 将任务与需求登记到 `config/matrix.json`（及可选清单 `config/inventories/*.json`）和 `config/profiles/<profile>.json`，审阅 `tddmathcheck pins` 后执行 `tddmathcheck approve <profile> --reason "..."` 与 `tddmathcheck verify <profile>`。

---

## 许可证

本项目采用 **GNU Lesser General Public License v3.0 (`LGPL-3.0`)** 授权，完整协议文本见 [LICENSE](LICENSE)。

第三方随附库 `third_party/nlohmann/json.hpp` 采用 MIT License 授权，见 [third_party/nlohmann/LICENSE.MIT](third_party/nlohmann/LICENSE.MIT)。
