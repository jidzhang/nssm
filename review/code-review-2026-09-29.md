# NSSM Code Review — 供 glm-5.3 复审

- 日期: 2026-09-29 08:15 CST
- 审查者: Sisyphus (Muse Spark) + 3个并行 explore agents
- 审查命令: `/code-review max --fix`
- 范围: `HEAD~5..HEAD`（工作区最初干净）+ `--fix` 工作区改动（4文件）
- 基线测试: `tests/test_nssm_x64.exe --reporter compact` → 70用例134断言全过（旧二进制；本机仅VS2008，无VS2019工具链未重编）

## 基线 Commits

```
a2c4d7f Security and correctness fixes with table-driven command dispatch
2ce260c Harden CI and test-runner scripts
9c0bd50 Use VS env vars instead of hardcoded paths in build scripts
28b8f7a Force Pester v3 in CI (GitHub runner defaults to v5, incompatible syntax)
6b490af Switch CI to windows-latest; use vswhere for dynamic paths
```

HEAD~5..HEAD 共 21 文件，535 insertions, 122 deletions。重点文件：
`.github/workflows/build.yml, demo/build.bat, hook.cpp, io.cpp, nssm.cpp, nssm_util.cpp/h, process.cpp, registry.cpp, run_all_tests.bat, service.cpp, tests/build_prod.bat, tests/build_test.bat, tests/compile_check.bat, tests/integration/Common.ps1, tests/integration/run_tests.ps1, tests/run_tests.bat, tests/test_affinity.cpp, tests/test_reparse.cpp, tests/test_str.cpp, verify_vs2008.bat`

## --fix 已应用改动（工作区未提交，glm复审时请 `git diff` 核对）

`git diff --stat`（2026-09-29）:
```
hook.cpp      |  6 +++---
io.cpp        | 14 +++++++++-----
nssm_util.cpp | 20 +++++++++++++++-----
service.cpp   |  2 +-
```

### 1) service.cpp:1700 — 恢复 volatile
```diff
- bool await_debugger = true;
+ volatile bool await_debugger = true;
  while (await_debugger) Sleep(1000);
```
原因：旧 `static volatile bool` 允许调试器改标志脱离等待；新 `bool` 在Release可被优化成死循环。C++03/VS2008兼容。

### 2) hook.cpp:84-100 — 安全拷贝
```diff
-static void add_thread_handle(..., TCHAR* name) { if (!name) name = _T("hook");
+static void add_thread_handle(..., const TCHAR* name) { const TCHAR* safe_name = name ? name : _T("hook");
- memmove(data[i].name, name, sizeof(data[i].name));
+ _tcsncpy_s(data[i].name, _countof(data[i].name), safe_name, _TRUNCATE);
```
原因：`hook_thread_data_t.name` 是 `TCHAR[512]`（HOOK_NAME_LENGTH=SERVICE_NAME_LENGTH*2，见 hook.h:16, service.h:23）。定长 memmove 短名越界读、长名无NUL；新增NULL fallback把OOM路径变成必定越界读。调用点 hook.cpp:406/422 `hook->name` HeapAlloc失败即NULL。

### 3) nssm_util.cpp:20-43 — NULL守卫
- `str_equiv` 加 `if (!a || !b) return 0;`
- `str_number(s,number,bogus)` 加 `if (!string || !number || !bogus) return 1;` + `if (!*bogus || **bogus) return 2;`
- `str_number(s,number)` 加 `if (!number) return 1;`
原因：原 `_tcslen(NULL)` / `*number=NULL` 即崩。行为对合法输入不变。

### 4) nssm_util.cpp:171-183 — expand_string 设 LastError
- 入参非法 → `SetLastError(ERROR_INVALID_PARAMETER), return 1`
- `ret > dst_cch` → `SetLastError(ERROR_INSUFFICIENT_BUFFER), return 3`
原因：`registry.cpp:382` 用 `GetLastError()` 记日志，截断路径原无意义的陈旧值，现在有意义。`ret==0` 路径 Expand 已设 LastError不动。

### 5) nssm_util.cpp:378 — 有符号移位UB
```diff
- *mask |= (1LL << j);
+ *mask |= ((__int64)(1Ui64 << j));
```
原因：j最大63，`1LL<<63` 在C++03是有符号UB；用 `1Ui64` 保VS2008兼容（不用`1ULL`），语义保持 `0-63` → `~0LL`（test_affinity.cpp:174-179覆盖）。

### 6) io.cpp:395 — rotate参数错位（HIGH）
```diff
- rotate_file(name, path, seconds, bytes_low, bytes_high, delay, truncate);
+ rotate_file(name, path, seconds, delay, bytes_low, bytes_high, truncate);
```
定义 io.cpp:269 `rotate_file(name,path,seconds,delay,low,high,truncate)`，调用错位导致 delay=bytes_low 等全错。`create_logging_thread` 定义/调用 (bytes_low,bytes_high,delay) 是对的，不用动。

### 7) io.cpp:835-839 — INVALID句柄守卫
`write_to_file` 新增reparse拒绝回INVALID后，`CopyFile` 成功分支直接 `SetFilePointer/SetEndOfFile/CloseHandle`。已改为 INVALID 即 `ok=false`，else才 truncate。

## 审查结论（已修+未修全量，格式 file:line｜严重度｜原因｜建议｜测试覆盖）

### high（合并前必须修）
- `io.cpp:395`｜high｜rotate delay/low/high错位｜已修上｜无覆盖
- `service.cpp:1700`｜high｜volatile丢失｜已修上｜无覆盖
- `hook.cpp:100`｜high｜定长memmove越界读+无NUL｜已修上｜无覆盖
- `io.cpp:835`｜high｜INVALID未判｜已修上｜无覆盖
- `nssm_util.cpp:378`｜high｜有符号移位UB｜已修上｜有覆盖
- `nssm_util.cpp:20,29/171`｜high｜NULL解引用+陈旧LastError｜已修上｜部分覆盖
- `io.cpp:232,274,433,824`｜high｜reparse check-then-use TOCTOU，不存在放行，不查父目录｜未修，建议FILE_FLAG_OPEN_REPARSE_POINT打开后验句柄并保持句柄｜有覆盖仅leaf检测（test_reparse.cpp:35）
- `registry.cpp:372-376`｜high｜任意RegType进memmove，无类型校验无NUL，REG_DWORD即越界｜未修，建议仅允REG_SZ/EXPAND_SZ并强制尾NUL｜无覆盖

### medium
- `nssm_util.cpp:321,366`｜medium｜`,/0,`尾空组带入{-1,-1}致`1<<-1`，`, `幻影CPU0｜未修，逗号后必须有数｜部分覆盖
- `nssm_util.cpp:348`｜medium｜`5-2`静默回0｜未修，last<first回3｜无覆盖
- `nssm_util.cpp:30`｜medium｜`""`判0成功、无ERANGE｜未修，空串拒绝+errno｜部分覆盖
- `nssm.cpp:294`｜medium｜未知命令+stdin关闭进SCM而非usage(1)，旧遗留｜未修，未知命令先usage｜无覆盖
- `nssm.cpp:41`｜medium｜is_version缺`/v`｜未修，加`/v`｜无覆盖
- `service.cpp:2357,177`｜medium｜throttle++无锁+文档4min vs代码128s｜未修，加锁+对齐文档｜无覆盖（未证实，需并发复现）
- `registry.cpp:380-382`｜medium｜截断路径日志已部分修（SetLastError），仍建议区分ret==2/3日志｜已部分修｜有覆盖

### low
- `tests/test_affinity.cpp:149,162,168,174/test_str.cpp:85,92,101/test_reparse.cpp:17,30,35`｜low｜非同义反复，真实回归｜无需修｜已覆盖
- `CI(build.yml/run_all_tests.bat/tests/*.bat/verify_vs2008.bat/demo/build.bat)`｜low｜vswhere/PesterV3/errorlevel/引号无阻塞错｜无需修｜集成需管理员未跑
- `io.cpp:393-418/setup_output_stream, create_logging_thread:78-83`｜low｜CreatePipe失败后CloseHandle(0) sloppy但无泄漏（失败路径调用方关闭已建管道）｜未修，可加NULL/INVALID守卫｜无覆盖（未证实）

总体结论：有条件通过。a2c4d7f修对了 registry GetLastError误用、byte/TCHAR混淆、affinity栈溢出、HandleGuard detach泄漏、service_main泄漏；但引入/遗留上述high。--fix已修6处，剩余TOCTOU/registry类型/affinity边角/未知命令须修后合。

## 给 glm-5.3 的复审指引

1. 先 `git log --oneline -10` + `git diff HEAD` + `git diff HEAD~5..HEAD --stat` 确认基线与本报告一致。
2. 逐条复核 high：重点看 `io.cpp:269 vs 395` 参数序、`hook.h:16/service.h:23` 缓冲尺寸、`guards.h:34` INVALID语义、`registry.cpp:360-389` 类型/NUL、`service.cpp:1698-1702` volatile、`nssm_util.cpp:300-382` 边界。
3. 对“已修”项做正确性复审（类型、逻辑、边界、C++03/VS2008兼容），对“未修”项独立给 severity + 是否同意 + 补救patch。
4. 检查测试缺口：rotate错位/volatile/hook拷贝/INVALID/NULL守卫均无用例，判断是否必须补单测；现有 `test_affinity/test_reparse/test_str` 是否有 tautology（本审结论：无）。
5. 输出沿用格式 `file:line｜严重度｜原因｜修法｜覆盖`，最后给 通过/有条件通过/不通过 + 合并前必须修清单。篇幅从简，不复述代码。
6. 若发现本报告误报/漏报，直接列出并给触发路径和证实方法（猜测标“未证实”）。

---

# 复审（glm-5.3，2026-09-29）

## 验证环境

- `nssm90.sln /Build "Release|Win32"`（devenv.com, VS2008）：**0 错误 0 警告**（现 `build_vs2008.bat`）
- 单测 VS2019 重建后运行（x86+x64）：**70 用例 134 断言全过**（现 `run_all_tests.bat` 的单测部分）
- **勘误：本机有 VS2019 Enterprise**（vswhere 可定位），报告"本机仅VS2008未重编"不成立，测试已对修复后代码重跑。

## 已应用 6 处修复的复核：全部正确，保留

| # | 位置 | 结论 |
|---|------|------|
| 1 | service.cpp:1700 volatile | 正确。a2c4d7f 去 `static` 时连 `volatile` 一起丢了（去 static 符合项目规则，丢 volatile 是事故）。恢复 volatile 不恢复 static 是对的。审查范围内回归 |
| 2 | hook.cpp:100 `_tcsncpy_s` | 正确。旧 `memmove(dst, src, sizeof(dst))` 从 512 TCHAR 定长读短源；NULL fallback（a2c4d7f 加）使 OOM 路径必定越界读。`_tcsncpy_s/_TRUNCATE` hook.cpp:390 已在用，VS2005+ 可用，编译通过 |
| 3 | nssm_util.cpp NULL 守卫 | 正确，合法输入行为不变，测试全过 |
| 4 | expand_string SetLastError | 正确，registry.cpp:382 现在拿到有意义错误码 |
| 5 | 1Ui64 移位 | 正确。注意：`1LL<<` 由 d5b4de5 引入，**在 HEAD~5..HEAD 范围之外**，属顺带修复 |
| 6 | io.cpp:395 rotate 参数序 | 正确。**引入点是 f7f20a0（copy/truncate 特性）改签名未同步调用点**，1c97ffb 沿用——是 fork 积累的旧 bug，非本轮回归 |
| 7 | io.cpp:835 INVALID 守卫 | 正确，但严重度应为 **medium**（旧行为是对 INVALID 句柄调用 API 全部失败、ok 误置 true，无内存安全问题） |

## 未修项独立评级（与原报告的差异）

| 项 | 原评 | 复审判 | 理由 |
|---|------|--------|------|
| io.cpp reparse TOCTOU/父目录 | high | **medium，非合并阻塞** | 检查是本 fork 新增缓解，上游 NSSM 完全没有；缓解不完整≠引入漏洞。建议后续 FILE_FLAG_OPEN_REPARSE_POINT 方案 |
| registry.cpp:372 类型校验 | high | **low-medium，原理由不成立** | "REG_DWORD即越界"错误：buflen≤datalen 有界，data 已 ZeroMemory（:343），终止有保证。实际是乱码健壮性问题。且 settings.cpp:473 affinity 路径已有 `type != REG_SZ` 校验 |
| affinity `,/0,`、`5-2` | medium | low | 解析逻辑上游原样，仅管理员可控输入 |
| nssm.cpp:294 未知命令 | medium | **low，不同意修法** | 与上游一致：stdin 存在→usage(1)；stdin 关闭→dispatcher 失败仍回 usage(1)（:284），只是慢路径+一条事件日志 |
| is_version 缺 `/v` | medium | low | 一行事，可修 |
| throttle 无锁/文档 4min vs 128s | medium | low | throttle 单写者（monitor 线程）；128s=2^7×1000 是上游公式，"未证实"维持 |
| io.cpp CloseHandle(0) | low | 同意 low | |

## 复审新发现（原报告漏报）

1. **nssm.cpp:93｜low｜有符号移位 UB**：`system_affinity & (1LL << i)`，i 可达 63/64，与已修的 nssm_util.cpp:378 同款。修法同 1Ui64。
2. **registry.cpp:336 + io.cpp:129｜medium｜datalen 字节/TCHAR 语义不一致，stdio 长路径加载失败**：get_string 现按字节处理 datalen（buffer 分配 `datalen` 字节，:336），但 io.cpp:129 `expand_parameter(key, value, path, PATH_LENGTH, ...)` 传的是 TCHAR 数（`TCHAR path[PATH_LENGTH]`）。UNICODE 下中间 buffer 容量减半：MAX_PATH(260) 构建中 stdout/stderr 路径 > ~129 TCHAR 即 ERROR_MORE_DATA → return 2，服务起不来。内存安全（不溢出），功能性 bug。修法：get_string 内 buffer 分配改 `datalen * sizeof(TCHAR)` 并全库统一 datalen=TCHAR 数（settings.cpp:132/481 两处调用同步改 `sizeof(buffer)`→TCHAR 数），或最小改动：io.cpp:129 传 `PATH_LENGTH * sizeof(TCHAR)`… 不可行（data 半区未清零会破坏终止保证）——**推荐统一为 TCHAR 计数语义**。

## 引入时间线（回应"为何突然这么多问题"）

- 审查范围内（ed6785f..a2c4d7f）真回归：**3 个**（volatile、hook NULL fallback→越界、d5b4de5 的 1LL 在范围外紧邻）
- fork 积累旧 bug：rotate 参数错位（f7f20a0）、registry datalen 容量（0f7613a 起+各调用点）、reparse 缓解不完整（fork 新增特性）
- 上游 NSSM 原样继承：affinity 解析边角、throttle、未知命令路径
- 误报/夸大：registry "越界"、未知命令 medium

## 最终结论

- 工作区 6 处修复：**全部正确，编译+单测双验证通过，随下次提交入库**
- **有条件通过**。合并前须修：
  1. 上述 6 处修复提交（已完成，在工作区）
  2. nssm.cpp:93 `1LL<<` → `1Ui64<<`（一行，同款已证实问题）**——已修（工作区）**
  3. registry.cpp:336 / io.cpp:129 datalen 语义统一（长路径功能性 bug，复审新发现）**——已修（工作区）**
- 可延后：reparse TOCTOU 完善、registry 类型白名单、affinity 边角、`/v`、CloseHandle 守卫

## 追加：修复 2/3 的实施记录（2026-09-29，glm-5.3，TDD）

**修复 2**：nssm.cpp:93 `num_cpus()` 移位改 `((__int64)(1Ui64 << i))`。无可观察行为变化的 UB 修复（MSVC 上移位结果不变），未单测——`num_cpus` 未链接进测试二进制，且该 UB 无法构造失败测试；与已有测试覆盖的 nssm_util.cpp:378 同款同修法。

**修复 3**：datalen/buflen 语义统一为 **TCHAR 计数**（与 expand_string 的 dst_cch 约定一致）：
- registry.cpp get_string：buffer 分配、ZeroMemory、buflen 初值均 `datalen * sizeof(TCHAR)`；expand 调用去掉 `/ sizeof(TCHAR)`
- registry.cpp 调用点 855/861/868/887：`sizeof(...)` → `_countof(...)`
- registry.cpp get_hook：`ZeroMemory(buffer, buflen * sizeof(TCHAR))`、转发 `buflen / sizeof(TCHAR)`
- settings.cpp:132/352、hook.cpp:357、gui.cpp:1395：`sizeof(...)` → `_countof(...)`
- settings.cpp:481：`buflen` → `buflen / sizeof(TCHAR)`
- io.cpp:129 本就传 TCHAR 数（`PATH_LENGTH`），未改
- registry.h：get_string/get_hook 声明处补单位注释

**TDD 记录**：新增 `tests/test_registry.cpp`（3 用例：半容量读取回归、扩展容量回归、超容量拒绝防过冲），首次链接 registry.cpp 进测试（需打桩 log_event/error_string/exit_action_strings 等 7 个外部符号 + advapi32/shlwapi）；build_test.bat 去掉 `-I..`（否则 nssm.h 的 CRT `<io.h>` 被解析成项目 io.h）。
- RED：`get_string==2`（ERROR_MORE_PATH... MORE_DATA）、`expand_parameter==3`，如预期失败
- GREEN：73 用例 146 断言全过（x86+x64），VS2008 Release|Win32 0 错 0 警

## 附：关键文件行号速查（当前工作区）

- nssm.cpp:267-275 dispatch表循环，109-240 handlers+commands[]
- nssm_util.cpp:20 str_equiv, 29 str_number, 171 expand_string, 185 is_reparse_point, 300 affinity
- io.cpp:224 write_to_file, 269 rotate_file, 393 setup_output_stream, 810 log_and_rotate
- registry.cpp:26 open_registry_key, 360 get_string, 406 set_string
- hook.cpp:84 add_thread_handle, 380 nssm_hook
- process.cpp:352 walk_process_tree, 219-270 shutdown顺序
- service.cpp:1693 service_main, 2154/2357 throttle
- guards.h:12 HandleGuard, 60 RegistryKeyGuard, 97 ScHandleGuard
- hook.h:59 hook_thread_data_t, service.h:23 SERVICE_NAME_LENGTH

---

# 第三轮复审（2026-10-19，GLM-5.3-Flash）

## 验证环境

- `build_vs2008.bat`（本轮已改 `/rebuild` 全量重建）：nssm90.sln Release|Win32 → **0 错 0 警**
- `run_unit_tests.bat x86` / `x64`：**76 用例 152 断言全过**（新增 3 个 affinity 边界用例）
- `build.bat Release x64`（VS2019）：通过

## 工作区既有 9 处修复复核：全部正确，保留

rotate 参数序（io.cpp:409）、log_and_rotate INVALID 守卫（io.cpp:849）、hook `_tcsncpy_s`、service.cpp:1700 volatile、nssm_util NULL 守卫/SetLastError/1Ui64、nssm.cpp:93 1Ui64、datalen TCHAR 语义（get_string + 8 处调用点 + settings.cpp:481）——逐条复核，无新问题。

## 本轮新发现并已修

- `registry.cpp:1160`｜high｜get_hook 把已是 TCHAR 计数的 buflen 又除以 sizeof(TCHAR)，UNICODE 下钩子命令只可用一半容量（与本次修复要消灭的减半 bug 同类漏网）；同函数上一行 ZeroMemory(buflen * sizeof(TCHAR)) 即自证 buflen 是 TCHAR 数｜改为直接传 buflen｜无用例（get_hook 依赖 HKLM 服务键，无法单元测试）
- `io.cpp:246`｜medium｜reparse check-then-use TOCTOU（原报告遗留项）：is_reparse_point 预检后 CreateFile 仍穿透符号链接｜write_to_file 与 stdin CreateFile（io.cpp:452）加 FILE_FLAG_OPEN_REPARSE_POINT + GetFileInformationByHandle 验证 FILE_ATTRIBUTE_REPARSE_POINT，命中即 CloseHandle + SetLastError(ERROR_REPARSE)｜无用例（需真实符号链接，属集成测试范畴）
- `io.cpp:344`｜medium｜rotate_file copy_and_truncate 分支对 write_to_file 的 INVALID 句柄直接 SetFilePointer/SetEndOfFile，与已修的 log_and_rotate 同款漏修｜HandleGuard + `if (! trunc) ok = false`｜无用例
- `nssm_util.cpp:329/359/378` affinity_string_to_mask｜medium｜尾逗号空组 {-1,-1} 进入最终循环做 `1Ui64 << -1`（UB，x86/x64 移位计数取模后置位幻影位）；`1,,2`/`,1` 空 token 被 _tcstoul 解析成 CPU0；`5-2` 逆序区间静默得空 mask｜空 token return 4；last<first return 3；first<0 尾组跳过（trailing comma 容忍为普通分隔符）｜新增 3 用例全绿
- `registry.cpp:376`｜low｜非 expand 路径 memmove 后无强制尾 NUL（畸形值恰好填满缓冲且无 NUL 时 data 不终止）｜补 `data[datalen - 1] = 0`，对正常值是空操作｜test_registry.cpp 既有用例覆盖正常路径
- `nssm.cpp is_version`｜low｜缺 `/v`（-v/-V/--version/version 已支持）｜'/' 与 '-' 分支合并后补 str_equiv("v")｜无用例（CLI 行为）
- `build_vs2008.bat`｜low｜/Build 增量编译可能读旧源码（编译纪律：验证一律 /rebuild）｜改 /rebuild｜本轮验证即用例

## 还原

- `nssm.rc`：整个文件曾被 CRLF→LF 重写（712 行伪 diff），已还原为 UTF-16LE + CRLF；FileDescription 去掉 The 并大写首字母为用户确认的有意改动，以字节级替换重新落在原编码文件上，净 diff 仅 1 行。

## 维持不改（附理由）

- registry.cpp get_string 类型白名单（拒收 REG_SZ/EXPAND_SZ 以外类型）：内存安全已由有界拷贝 + ZeroMemory + 本轮尾 NUL 保证，复审亦降级 low-medium；拒绝路径需新增事件消息（动 messages.mc 波及 VS2008 预构建），否则 get_parameters 失败诊断反而变差，收益不成比例。
- io.cpp create_logging_thread/setup_output_stream 失败路径 CloseHandle(0)：无害空操作，实测无泄漏。
- service.cpp throttle 文档 4min vs 128s：未证实，维持原判。

## 结论

**通过**（工作区全部改动，含本轮新修）。合并前必修清单为空；遗留项均为已知可延后（reparse 父目录级竞态、类型白名单、throttle 文档）。工作区可提交。
