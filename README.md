# Spec Flow · 工程化数学验证模板

这是可独立解压运行的完整项目。根目录有 C++23 证据驱动器、原生证明与测试、政策门禁、Typst 规格报告和 Git 钩子。原始 HTML 讨论收录在 `archive/`。下文所有命令均在解压后的 `spec-flow/` 根目录运行。

| 想看什么 | 入口 |
|---|---|
| 本地运行 Hello 模块与 512 个报文向量 | `make` |
| 重新验证全部七项义务 | `make verify` |
| 检查反例、过期证据、空泛结论和工具故障 | `make test-formal` |
| 生成当前发布规格 PDF | `make doc`，输出在 `.build/specification.pdf` |
| 只用本地工具生成开发版 PDF | `make doc PROFILE=local` |
| 生成一份可交付的证据归档 | `make archive`，输出在 `.build/archive/` |
| 查性质、范围和对应的原始证据 | `.build/archive/example-run/report.json` 及各义务子目录 |
| 检查项目自洽性与各后端能力 | `make check`（支持 `MODULE=...`、`STRICT=1`、`JSON=1`） |
| 检查验证器自身是否仍会拒绝坏输入 | `make selftest` |
| 构建发布二进制与校验和 | `make release`，输出在 `.build/dist/` |
| 安装到 PATH | `make install PREFIX=/usr/local` |
| 初始化平铺项目骨架 | `mathcheck init [dir]`（按需附带 `./bin/mathcheck`） |
| 打成即用型平铺发行包 | `make dist`，输出在 `.build/dist/`（附外部 `.sha256`） |
| 加一条需求 | `make require-add ID=R-0001 TITLE=... TASK=hello.behavior` |
| 退役一条需求 | `make retire ID=HELLO-02` |
| 从实际运行草拟用例清单 | `make draft ID=hello.behavior` |
| 批准新的指纹 | `make approve`（或 `mathcheck approve <profile> [task]`） |

Hello 模块提供原始 Bash 业务代码、两个在 Typst 中呈现的需求和带需求 ID 的完整用例报告。`HELLO-01` 有通过证据；原始教学需求 `HELLO-02` 继续显示 uncovered。门禁要求登记的测试通过，发布是否必须覆盖每条需求由项目自行制定。Typst 汇总来自本次所选政策的证据。不同策略的证据不会套用同一个发布结论。
`make check` 只读文件、不跑任何义务：按 `version` / `registry` / `tasks` / `policies` / `capability` 五个平等模块检查项目自洽性、墓碑连续性、清单静态绑定与主机能力（支持 `mathcheck check [module] [--strict] [--json]`，也可运行 `mathcheck --help` 查看全部命令）。它永不写 `.build/evidence`——描述的是能力，不是真值。

`make test-tag` 和 `make test-all` 都运行全部发布义务。`lefthook.yml` 将提交连接到本地策略，推送连接到发布策略。启用仓库钩子时运行 `lefthook install`。`make dev` 需要 Git 工作树、entr 和 tinymist。Agent stop hook 连续三次失败后结束自动重试，独立提交门禁仍会报告失败。

面向 Linux 的 C++23 验证模板。一个项目可以使用 C++ 实现、SMT-LIB 规格和 Rocq 定理，并为某次合并或发布声明必须取得的证据。模板按不同证据的原始含义判定是否满足门禁。

## 需求与验证的双向矩阵

打开 `.build/archive/specification.pdf` 即可看发布矩阵和实际范围。行是需求，列是验证义务。每条边只声明一次，报告同时生成行索引和列索引。同一用例可绑定多个需求，同一需求可要求多个不同验证方法。CLI 可以向任一方向查询：

```sh
make verify
make trace ID=CODEC-RT
make trace ID=codec.wire.vectors
```

**批准与观测。** `config/matrix.json` 给出需求正文和形式验证列的绑定。用例列引用独立清单，如 `config/inventories/hello.json`；该文件列出批准的用例 ID 及需求集合，并作为对应义务的契约输入。报告可以使用单个 `spec_id` 或非空、无重复的 `spec_ids`。只有完整输出的 (ID, 绑定集合) 与清单严格相符，且每项实际通过，整列才返回 tested。重复 ID、空绑定、坏状态、错作用域会拒绝。缺项、多项和错绑保留逐项差异。部分报告保留有效反例，跳过的用例保留 skipped。明确批准的空清单允许 0 项，不能为任何需求提供支持。

**门禁。** `config/profiles/<profile>.json` 的 `matrix.required` 规定哪些行必须获得支持。门禁同时检查必需义务与必需行。全无绑定为 uncovered，全在其他策略范围内为 outside-profile，只有部分列在本策略内为 partial-profile。只有所有关联边都获得其声明范围内的支持才返回 supported。已定位到合法绑定的失败用例构成行的 counterexample。多性质后端的整体反例保留在列上，未定位的需求行保持 open。单元格不表达“CBMC、Rocq 或测试哪个更强”，范围和前提随原始证据保留。

**维护。** 修改需求目录或用例清单后，用 `make check`（以及 Git `HEAD` 漂移提示）核对变更并运行 `make approve`（或 `mathcheck approve <profile>`）更新批准指纹；改动源码后由 `make verify` / `make gate`（支持 `--json`）检验具体过期原因。没有用例后端的策略显示“不适用”。PDF 和 CLI 都使用驱动器写入的同一份矩阵。未配置 matrix 的自定义策略仍可按义务单独判定。

## 从源码运行

在本目录运行。基础依赖为 GCC（本包用 14.2 验证）、GNU Make、Bash、GNU timeout 和 jq。nlohmann/json 3.11.3 已随源码附带；SHA-256 由 src/sha256.hpp 自带实现并静态链接，发布二进制没有运行时依赖。make release 产出 .build/dist/mathcheck-<版本>-<架构>-linux 及其 .sha256；同一工具链下在不同路径构建得到逐字节相同的产物，mathcheck --version 打印的自哈希与发布哈希一致。

```sh
make verify PROFILE=local
make gate PROFILE=local
make test
```

local 运行 Hello 教学模块，也会实际编译 C++ 编解码器并比较 512 个合法报文。完整验证另外需要 PATH 中的 z3、cbmc、rocq 和 rocqchk，Rocq 需要匹配的 Stdlib。在本次运行中使用了 Z3 4.13.3、CBMC 6.11.0 和 Rocq/Stdlib 9.2。

```sh
make verify
make gate
make test-formal
```

`verify` 每次重新执行。命令退出 0 表示所选策略的全部义务已获准并取得相应证据。非零时查看打印的原因和 `.build/evidence/run-*/report.json`。单项的 stdout/stderr 在该运行的义务子目录 `run.log` 中。

`gate` 重新校验最近一次运行的策略、命题指纹、声明的输入、工具身份、证据文件和证据类型。上次运行中断时，门禁发现报告尚未发布，会返回失败。不同验证进程通过文件锁串行发布结果。

`refresh` 用于只重做过期义务。只有设置 `MATHCHECK_TOOLCHAIN_LOCK` 指向项目维护的不可变环境标识文件，且旧证据的所有校验均通过时，才复用成功结果。CI 可以把实际容器镜像 digest 写入这个文件。缓存复用保留原观察时间和运行目录。没有环境标识时 refresh 全部重做。驱动器能哈希显式输入和可执行文件，系统库、Rocq 插件及编译器内部组件的完整身份由项目提供的环境标识承担。验证包内的 tools.sha256 记录此次下载的工具包，仅供查阅。

## 七条实际义务

| ID | 命题与验证边界 |
|---|---|
| hello.behavior | 通过原始模块入口执行带 HELLO-01 绑定的 Bash 测试，并校验范围、清单完整性、用例 ID 唯一性与判定。 |
| reducer.frame.model | Z3 对整数索引的抽象数组验证一次完整替换与旁观模块保持。先查前提可满足，再查结论的否定不可满足。 |
| reducer.frame.cpp | CBMC 直接读取生产头文件。对所有合法目标、不同的旁观者、任意清单字节验证替换规律。4 个模块、每模块 8 位，循环展开 5，并启用展开断言和命名断言可达性检查。 |
| history.induction | Rocq 对两种状态和事件类型参数化证明。已知初始对应，且每个合法步骤保持对应关系，则任意有限合法历史保持对应。单步精化是定理的显式前提。 |
| codec.roundtrip.model | Rocq 对列表模型证明两个标记值以及所有小于 256 的自然数载荷均满足解码逆转编码。 |
| codec.wire.cpp | CBMC 对生产头文件验证所有合法消息的往返、两字节输入的标签识别和一字节输入的拒绝。 |
| codec.wire.vectors | 实际 C++ 编译器生成的程序检查全部 512 个合法报文的线路字节和往返结果。 |

release 是上述七份证据的合取。它保留每份证据的独立范围。通用的历史归纳定理仍带有前提，当前模板没有宣称任意容量的 C++ 程序精化了 Rocq 模型。局部有界实现结论也不会自动升级为无界实现定理。两个例子的应用头文件使用 CBMC 可解析的 C++ 子集，宿主驱动器使用 C++23。

## 把自己的项目接进来

1. 把真实程序或库作为 subject，把命题签名、harness、形式规格或参考向量按其角色放入项目。参考 `config/tasks/reducer.frame.cpp.json`。每项列出 ID、命题、范围、假设、后端、输入、命令参数及超时。
2. 在 `contracts` 中列出修改后必须重新批准的文件，例如 CBMC harness、公开定理类型和格式定义。在 `subjects` 中列出可以修改但必须重新验证的文件，例如 C++ 实现或 Rocq 证明。把所有影响结果的间接项目输入也列入；每项验证在独立的暂存目录中运行。
3. 运行 `make pins` 查看命题指纹。审阅语义差异后，在 `config/profiles/<profile>.json` 登记该义务、指纹和接受的证据类型。修改政策是显式决定。运行验证不会自动批准缩小的范围或替换过的 harness。
4. 执行 `make verify PROFILE=<profile>`。新后端只需提供 `adapters/<name>.sh` 和原生输入。适配器从暂存目录的 `task.json` 读参数，将原始产物保存在该目录，成功完成检查后写一个单行 `verdict`。驱动器将工具退出异常和超时单独处理。插件脚本、规格和发布策略均是受版本控制的可信项目代码。

无需定义通用的证明语言。签名能用 Rocq 就保留 Rocq，数组规律可以直接写 SMT-LIB，C++ 的内存及机器整数语义可以交给实际实现 harness。命题指纹涵盖任务定义、契约文件和适配器。实际输入指纹另包含生产源码、验证器程序、已声明工具的路径和 SHA-256、声明环境变量值的摘要及可选工具链锁。

## 不同结论的处理

| 结果 | 保存的证据或下一步 |
|---|---|
| unsat | 原始查询、前提可满足结果及反例查询的求解结果 |
| bounded | 指定的断言、机器模型下的属性输出、可达性结果和展开边界 |
| kernel-checked | 公开命题的签名检查、`Print Assumptions` 输出、编译对象和独立 rocqchk 的成功退出。示例策略要求全局无额外公理；定理参数中写出的前提仍保留。 |
| tested | 已编译的检查器和向量检查日志 |
| counterexample | Z3 模型、CBMC 轨迹或原生测试的失败输入 |
| vacuous / insufficient-bound / unknown | 前提不可满足、需要的断言不可达、展开不足或求解未知，均保持义务开放 |
| unavailable / timeout / tool-error / open-assumptions | 保留原因或工具日志，并阻止接受该义务 |
| unapproved | 命题、边界、harness 或适配器已经偏离策略批准的版本 |

`make test-formal` 在临时副本中主动制造陈旧证据、产物丢失、实现错误、不可满足前提、缺失工具、求解未知、超时、未批准的边界调整和 Rocq 的 Admitted，并检查门禁确实拒绝。它还接入一个额外测试后端，验证扩展无需改 C++ 驱动器。

## 交付的实际验证记录

`make archive` 把最近一次运行连同渲染结果封成一份可交付的归档：`.build/archive/example-run/report.json` 及其各义务子目录、`.build/archive/specification.pdf`、`.build/archive/specification-data.json`。它是派生物，随时可由 `make archive` 重建，因此不纳入版本控制。`notes/mutant/` 是手写的变异实验记录：把完整清单替换误改为位或累加后 CBMC 找出的反例。编译、检查与测试流程均不需要 Python。
