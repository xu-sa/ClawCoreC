# ClawCore — LLM Agent 运行时库（C）

本文档是**当前代码**（2026-12）的架构总结，供后续接手/协作的 LLM 快速建立心智模型、知道怎么编译运行、并避开已知陷阱。

## 1. 一句话定位

`ClawCore` 是一个纯 C 的**跨平台 LLM Agent 运行时库**（共享库 `libClawCore.so`）。上层创建 `claw_profile`（一个独立对话上下文），向 OpenAI 兼容的 LLM 服务发起多轮对话、让 LLM 调用本地工具，并负责**上下文记忆（自定义内存池，非逐条 malloc）**与**会话/配置 JSON 持久化**。设计目标包含 ESP32 等小内存、无堆碎片、FreeRTOS 的嵌入式平台。

## 2. 构建与运行

平台由**环境变量**三选一（都不设则默认 Linux）：

| 环境变量 | 编译宏 | 依赖 |
|---|---|---|
| （不设） | `CLAW_LINUX` | 系统 `libcurl` + `pthread`（`find_package(CURL/Threads)`） |
| `TOOLCHAIN_WINDOWS` | `CLAW_WINDOWS` | `lib/windows/curl/lib/libcurl.a` 静态链接 + `ws2_32 crypt32 wldap32 bcrypt iphlpapi secur32 normaliz` |
| `TOOLCHAIN_ESP32` | `CLAW_ESP32` | 只加 `CLAW_ESP32` 宏、设 `PROJECT_PATH=esp32`，**不配置 include/链接** —— ESP32 走 ESP-IDF 组件系统（`esp_http_client`、FreeRTOS、littlefs），不是本 CMake 工程 |

Linux 构建（`build/` 已存在，可增量）：

```sh
cmake -B build -G Ninja
cmake --build build
```

产物（`CMAKE_RUNTIME/LIBRARY/ARCHIVE_OUTPUT_DIRECTORY` 指向 `output/<platform>/`）：

- `output/linux/lib/libClawCore.so` —— 主库
- `output/linux/lib/libToolKitfiles.a` —— 示例工具包（静态库）
- `output/linux/lib/libToolKitscheduler.a` —— 定时任务工具包（静态库，跨平台）
- `output/linux/bin/ClawCoreTest` —— 示例可执行程序（入口 `app/main.c`）
- `build/lib/cJSON/libcJSON.a` —— 第三方 cJSON（`add_subdirectory` 在输出目录设置之前，所以落在 `build/` 下）

`.test/` 是**独立** CMake 工程（`project(ClawTest)`），依赖主库已构建，`add_compile_definitions(ClawTest)`；`Toolexecutor.c` 的 `#ifdef ClawTest` 分支会关闭真实 `claw_AddMsg`（改为打印），仅供单元测试用。`app/` 的默认构建**不**定义 `ClawTest`。

⚠️ 切换平台（Linux↔Windows）必须清掉 `build/`（至少 `CMakeCache.txt` + `CMakeFiles/`）再重新 configure；`CMakeLists.txt` 在 `project()` **之前**按环境变量把 `CMAKE_SYSTEM_NAME` 设为 cache 变量 `Windows`，CMake 不会在旧系统快照上自动切换。

## 3. 目录结构与职责

```
include/
  ccoreAPI.h      公开 API：claw_profile/claw_tool/claw_toolkit/claw_event 结构、
                  provider/资源模式宏、profile 与 toolkit 生命周期入口，
                  以及 filesystem.c 的 claw_util_file_* 持久化函数声明（由 ccoreUtils.h 移入，便于用户覆盖/使用）
  CCoreMem.h      自定义消息内存池的公开接口与数据结构
  ccoreUtils.h    "多数使用者不直接用"的定义：claw_msg/claw_message_type/
                  claw_round_state/ClawPrint + claw_AddMsg/GetMsg/Claw_Command/Claw_CleanUp；
                  其后是跨平台锁/信号量/线程宏 + ClawProvider/ClawModel/ClawBalance + utils 声明
                  （原 claw_util_file_* 声明已移至 ccoreAPI.h）；文件末尾整合了 timestamp 声明：
                  `CLAW_TIMESTAMP_MAX=15` 与 `claw_time_prefix()`（原 ccoreTime.h）
  jsmn.h          第三方轻量 JSON tokenizer（响应/模型列表解析用，非 cJSON）
  ccoreTime.h     空壳兼容头（仅保留 include guard / extern "C"；时间戳声明已移到 ccoreUtils.h）
lib/cJSON/        第三方 cJSON（工具定义、余额、文件持久化用）
src/
  Ccore.c         核心：EventQueue 定义与队列线程、profile 生命周期(run/stop)、
                  ProcessRound 一轮对话状态机、claw_AddMsg/claw_GetMsg
  CcoreMem.c      内存池实现（Init/AddBlock/RemoveBlock/GetBlock/Compact/GetPosition）
  CcoreCommands.c "/" 前缀运行时命令（help/toolkit/model/fetch/balance/profile/context）
  Ccoredata.c     全局数据：ClawProvider 表（能力/方言）+ 全局锁 Mutex1..7 定义
  Ccoretoolkit.c  toolkit 全局注册表 + profile 挂载/卸载/assign
  utils/
    JsonBuilder.c   把上下文流式拼成 OpenAI 兼容 chat/completions 请求体（分块，免整体 malloc）
    httphandler.c   libcurl / esp_http_client 的 POST/GET 封装（请求流式发送、响应动态收集）
    parsers.c       jsmn 解析 LLM 响应（claw_util_llm_parser，in-place 无分配）；
                    cJSON 解析模型列表 / 余额（claw_util_model_parser / claw_util_balance_parser）
    Toolexecutor.c  解析 tool_calls → 查 tool → 调回调 → 写回内存池
    filesystem.c    profile/chat 的 JSON 持久化（list/save/load/delete）；
                  Profile 与 Prompt 分离：Profile JSON 存参数，SystemPrompt 单独存 agent.md
    timestamp.c     claw_time_prefix 实现：13 位秒级时间戳（time(NULL)，失败时退化为递增序号）；
                    传入 buffer 需 size >= CLAW_TIMESTAMP_MAX(15)，否则返回 NULL（声明在 ccoreUtils.h 末尾）
app/
  main.c           示例：启动 profile、投递带图 UserRound/命令，演示 run/stop 与多 profile 共享队列
  toolkits/files/  示例工具包 "Filemanager"（5 个 stub 工具），演示 claw_tool/claw_toolkit 定义
  toolkits/bash/   示例工具包 "Bash"（单工具 bash，Linux-only）：白名单命令 + 无 shell 的 fork/exec
                   + realpath 路径沙箱 <Root>/<ID>/work；权限级别由宿主用 toolkit_bash_set_permission() 设置
  toolkits/fileedit/ 示例工具包 "FileEdit"（read_lines/write_file/insert_lines/delete_lines/replace_lines，
                   按行编辑，同样限制在 <Root>/<ID>/work，Linux-only）
  toolkits/common/claw_sandbox.h  两个工具包共用的 header-only 路径沙箱校验（realpath + 根前缀）
  toolkits/scheduler/ 定时任务工具包 "Scheduler"（sched_add/sched_list/sched_cancel/sched_load，
                   后台线程按 due_ms 触发一次性任务，回调由宿主注入；跨平台使用 PLATFORM_MACRO）
```

⚠️ 头文件方向：`ccoreAPI.h` **不包含** `ccoreUtils.h`。只 include 前者能拿到 profile/事件/工具包 API，拿不到 `claw_msg`、`claw_AddMsg/GetMsg`、`ClawPrint`；需要时显式 include `ccoreUtils.h`。`ccoreUtils.h` 自身不 include `<stdio.h>`，用 `ClawPrint` 前要自备（否则 `fprintf` 隐式声明报错）。`ClawPrint(...)` 的格式为 `[<13位时间戳>-<调用函数名>]: <消息>`：宏内先声明 `char __buf__[20]` 并调用 `claw_time_prefix(__buf__, 20)`，再打印 `__VA_ARGS__` 并 `fflush(stdout)`。

## 4. 核心数据模型

### 4.1 claw_profile（独立对话会话，`include/ccoreAPI.h`）

关键字段：

- `struct CCoreMem* Memory`：消息内存池指针（`claw_profile_run` 时才在队列线程内 `calloc` + `CcoreMem_Init`）
- `struct EventQueue* Queue`：所属事件队列（共享或专属）；**`EventQueue` 结构体只在 `src/Ccore.c` 定义**，公开头里只有前置声明
- `unsigned int ID`、`unsigned int ToolCount`、`unsigned char ToolkitCount`
- `claw_toolkit* toolkits[CLAW_MAX_PROFILE_TOOLKITS=16]`：本 profile 已启用工具包，只存指针，toolkit 本体由调用方保活
- `char ResourceOption`：`ClawDedicated(1)` = 每次调用独立 heap 缓冲、不加全局锁；`ClawShared(0)`（默认）= 复用文件级全局静态缓冲 + 对应 Mutex 串行化。当前使用者是 `httphandler.c`（请求/响应缓冲 + `Mutex3`）和 `Toolexecutor.c`（`ToolOutPut` + `Mutex4`）
- `char state`：profile 是否已挂载运行（`claw_profile_run` 的 `new_connection` 置 1，`disconnect` 置 0）
- `llm.api`（`char*`，堆分配指针，**不再是固定数组**）/ `llm.model[64]`：`api` 默认 `NULL`（`main.c` 里 `.llm.api=NULL` 是合法的聚合初始化）；赋值走 `strdup` 并先 `free` 旧值（`/profile set Api`、`load profile`），长度无上限（不再有 50/120 截断问题）；`save profile` 时 NULL 写成 `"None"`。⚠️ `disconnect` 只释放 `SystemPrompt`，**不释放 `llm.api`**（由调用方负责 free 或接受进程级保留）；且 `httphandler.c` 与 `/profile status` 直接用 `pf->llm.api[0]` 判空，**未做 NULL 检查**，使用前必须保证 `llm.api != NULL`
- `llm.Provider`（`unsigned char`）：`ClawLLMProviders[]` 的下标，用 `claw_provider_get()` 取元数据
- `parameter`：`SystemPrompt`（`char*`，heap）/ `max_tokens` / `temperature` / `top_p` / `MemoryPage` / `MaxMessage` / `ReasoningEffort`(0..3) / `tool_choice` / `stream`（当前恒 false）
- `Root`（`char*`）：持久化数据根目录，**调用方管理、库不 free**；NULL/空串回退到环境变量默认（见 §5.8）。同一进程可给不同 profile 设不同 `Root` 实现按用户/租户隔离

内置 6 家 provider（下标持久化，新增请追加到表尾）：DeepSeek=0、OpenAI=1、OpenRouter=2、SiliconFlow=3、Moonshot=4、**XAI=5**（`https://api.grok.com/v1/chat/completions` / `https://api.grok.com/v1/models`，`CLAW_CAP_MODELS`，无余额接口，方言 `CLAW_MODELS_OPENAI` + `CLAW_BALANCE_UNSUPPORTED`）。⚠️ `ccoreAPI.h` 的 `CLAW_PROVIDER_*` 宏目前只定义到 `MOONSHOT=4`，**没有 `CLAW_PROVIDER_XAI`**；选用 XAI 用数字 `5` 或 `/profile set Provider XAI`（也接受 1-based 序号 `6`）。

### 4.2 claw_msg（一条消息，`include/ccoreUtils.h`）

5 种类型（`claw_message_type`）：`empty=0, system=1, user=2, llm=3, tool=4`。按类型携带字段：

- 公共：`content`
- user：`user.user_id`、`user.user_img`（图片**只存指针引用**，见 §5.3）
- llm：`llm.llm_reasoning`、`llm.llm_toolcall`（JSON 字符串）、`llm.finsih_reason`、`llm.tokenin/tokenout`
- tool：`tool_id`

### 4.3 claw_tool / claw_toolkit（工具）

```c
typedef struct { char* name; char* description; char* parameters; /* JSON Schema 字符串 */
                 void (*tool)(void* pf, claw_toolparameter* params, unsigned int num, char* output, unsigned int limit); } claw_tool;
typedef struct { char* name; char count; const claw_tool* tools; } claw_toolkit;
```

工具回调第一个参数 `void* pf` 是执行该工具时所属的 `claw_profile*`（实际类型为 `claw_profile*`，用 `void*` 避免头文件依赖），工具可借它读取 profile 配置（model/provider/parameter 等）；`Toolexecutor.c` 调用点为 `t->tool(pf, params, pnum, msg->content, TOOLOUTPUTSIZE)`，示例工具包 `app/toolkits/files/file.c` 已同步为 5 参数。回调直接往 `output`（限 `limit` 字节）写字符串结果。挂载到 profile 有三条路径（都在 `src/Ccoretoolkit.c`，受 `Mutex6` 保护）：

- `claw_toolkit_register`：进全局注册表 `ClawToolKits[CLAW_MAX_TOOLKITS=64]`
- `claw_profile_enable_toolkit(pf, name)`：按名从全局表查，挂到 `pf->toolkits`
- `claw_profile_assign_toolkit(pf, tk)`：跳过全局表，直接挂调用方持有的 `const claw_toolkit*`

卸载：`claw_profile_disable_toolkit(pf, name)`；`claw_toolkit_unregister(name)` 从全局表移除。均返回 `ClawOK(1)`/`ClawError(0)`。

⚠️ 实现细节（当前代码，已核对）：所有路径只保存 `claw_toolkit*` 指针（`const` 被 cast 掉），toolkit/`tools`/字符串必须比 profile 活得久。`assign`/`enable` 已做**入参校验与同名查重**（同名/槽位满返回 `ClawError`），不再有旧版的"无条件返回 ClawOK + 重复计数"问题；槽位上限即 `CLAW_MAX_PROFILE_TOOLKITS=16`。

**内置示例工具包**（bash / fileedit 为 Linux-only，`app/CMakeLists.txt` 在 `TOOLCHAIN_WINDOWS`/`TOOLCHAIN_ESP32` 时不编译；scheduler 跨平台构建）：

- `app/toolkits/bash/bash.c`（toolkit 名 `Bash`，`toolkit_bash_register()`）：单个 `bash` 工具。命令走**白名单**（只读：`cat/ls/grep/find/...`；写：`mkdir/rm/cp/mv/touch/ln/rmdir/...`，`find` 拒绝 `-exec/-delete/-fprint*` 等），不经过 shell，`fork`+`execve` 绝对路径执行；子进程 cwd 固定 `<Root>/<ID>/work`，环境清空为 `PATH=/usr/bin:/bin`、`HOME/TMPDIR=<work>`；进程组超时（默认 10s，`CLAW_BASH_TIMEOUT_MS`）+ CPU/文件大小 rlimit。每个参数用 `realpath` 校验必须落在 `work` 内（`..`、绝对路径、符号链接逃逸都会被拒）。权限级别 `toolkit_bash_set_permission()`：`CLAW_BASH_PERM_DENY(0)` / `READONLY(1)` / `WORKSPACE(2，默认)`，是宿主控制的进程级设置，**不是** LLM 可传的参数。
- `app/toolkits/fileedit/fileedit.c`（toolkit 名 `FileEdit`，`toolkit_fileedit_register()`）：`read_lines`（输出 `行号<TAB>内容`）、`write_file`、`insert_lines`（`line=0` 开头、`line=N` 在 N 行后、`line=-1` 末尾）、`delete_lines`、`replace_lines`；路径同样经 `claw_sandbox.h` 强制在 `<Root>/<ID>/work` 内；写回用 `.clawtmp` + `rename` 原子替换；单文件上限 `CLAW_FILEEDIT_MAX_FILE=4MB`、行数上限 `CLAW_FILEEDIT_MAX_LINES=100000`。
- `app/toolkits/scheduler/scheduler.c`（toolkit 名 `Scheduler`，`toolkit_scheduler_register()`；参考 `ESPclaw1/main/toolkits/scheduler`）：4 个工具 `sched_add(delay_seconds, task)` / `sched_list` / `sched_cancel(index)` / `sched_load`（读 `<Root>/<ID>/work/scheduler.json` 的 `{"tasks":[{"delay_seconds":N,"task":"..."}]}`，去重）。后台线程每 `CLAW_SCHED_TICK_MS=200` 检查全局任务表（`CLAW_SCHED_MAX=32`、`CLAW_SCHED_TASK_MAX=256`）；到期任务是一次性的，触发时调用宿主注入的 `scheduler_set_trigger(fn)`（在调度线程上执行，`fn(pf, task_text)`），由宿主自己构造 `claw_event_SystemRound` 并设置 `Whom`/`ChannelResponse`（见 `main.c` 的 `SchedulerTrigger`）；未注入 trigger 时任务触发即丢弃。`scheduler_clear(pf)` 清某 profile 全部任务（profile 停止/销毁前调用），`toolkit_scheduler_shutdown()` 停线程并清空。线程/锁用 `ccoreUtils.h` 的 `PLATFORM_MACRO`（Linux/Windows/ESP32）。⚠️ 任务保存 `void* profile` 指针，profile 销毁前必须 `scheduler_clear`；trigger 在调度线程上调用，不能阻塞太久（队列满时 `PostEvent` 会阻塞调度线程）。
- 两个 Linux-only 工具包（Bash/FileEdit）都在 `main.c` 中注册（`#if defined(CLAW_LINUX)`），默认不 enable 到 profile；宿主可用 `claw_profile_enable_toolkit(&pf, "Bash"/"FileEdit")` 或 `/toolkit enable ...`。Scheduler 在 `main.c` 中无条件注册并演示了 `SchedulerTrigger`；同样需要宿主 enable 才能给 LLM 调用。

### 4.4 claw_event（投递到队列的工作单元）

类型：`UserRound / SystemRound / UserCommand / disconnect / new_connection`。字段：`Whom`、`payload`、`UserName`、`Img`、回调 `ChannelResponse(Whom, ID, output)`（`ID` 为对应 profile 的 `ID`，`output` 不可 free）与 `CleanUp`、`profile`（队列线程处理前由 `claw_profile_PostEvent` 回填）。事件结构体在 `PostEvent` 里**按值**复制进环形缓冲，调用方的 `payload`/`Img` 内存要活到事件被消费完（图片由 `CleanUp` 负责 free）。

**注意** `void* Whom` 是新改字段替代原本的`unsigned int Id`，其作用是直接交给ChannelResonse函数用来确定‘消息该发给谁’的

`ChannelResponse` 可以为 NULL：`Ccore.c` 的所有回调点都先判空（`if(evt->ChannelResponse)`），缺省时静默跳过、不会崩溃。

## 5. 运行机制（心智模型）

### 5.1 事件队列与线程

`EventQueue`（`src/Ccore.c`）：固定容量 `CLAW_MAX_PENDING_EVENT=5` 的环形缓冲 + 三个信号量 + 一个互斥锁 + 工作线程。`claw_profile_run` / `claw_profile_stop` 的签名是**三参数**：

```c
void claw_profile_run (claw_profile* pf, struct EventQueue* Queue, char flag);
void claw_profile_stop(claw_profile* pf);
```

`claw_profile_run`：

- `Queue` 非 NULL → 绑定到该已存在队列（**覆盖 `flag`**），多个 profile 可共享一个队列线程；
- `Queue` 为 NULL 时看 `flag`：`ClawDedicated(1)` → 新建专属 `EventQueue`；`ClawShared(0)` → 用全局静态 `ClawMainQueue`；
- 若 `pf->Queue` 已绑定则跳过绑定；若队列 `count==0` 才 `THREAD_CREATE` 起 `ClawQueueLoop` 线程，并等待线程置好 `count=1`；
- 然后投递 `new_connection` 事件并阻塞等待线程完成（`SEM_WAIT(SemaphoreState)`）。

队列的 `count` 是"挂载的 profile 数"。线程启动即 `count=1`，后续每次 `new_connection` 事件 `count+=1`（首个事件用局部标志 `_i` 跳过，因为首个 profile 已在启动时计过），`disconnect` 事件 `count-=1`；`count` 归零后线程退出并自清理（销毁信号量/互斥/线程句柄，专属队列连 `EventQueue` 一起 free）。

`new_connection` 分支在队列线程内执行：`calloc(CCoreMem)` → `CcoreMem_Init(pf->Memory, pf->parameter.MemoryPage)` → **成功才置 `pf->state=1`**（`!pf->Memory || !pf->Memory->Mem` 视为失败，`state` 保持 0）；调用方以 `pf->state` 判断该 profile 是否初始化成功。
`disconnect` 分支在队列线程内执行：`Q->count-=1` → `CcoreMem_DeInit(pf->Memory,1)` + `free(pf->Memory)` → `pf->Memory=NULL`、`pf->state=0`，并 `free(pf->parameter.SystemPrompt)` 后置 NULL。

`claw_profile_stop`：投递 `disconnect` 并等待完成；若 `count==1`（最后一个 profile）则 `THREAD_JOIN` 线程并销毁队列；最后 `pf->Queue=NULL`。

⚠️ **`claw_profile_run` / `claw_profile_stop` 都是同步阻塞调用，且全程持有 `Mutex7`**（从 `MUTEX_LOCK` 到 `MUTEX_UNLOCK`，因此各 profile 的 run/stop 彼此串行）：

- 队列互斥锁与三个信号量由 `claw_profile_run` 在**起线程之前**创建（不在线程内），随后 `THREAD_CREATE` → `SEM_WAIT(SemaphoreState)` 等线程把 `count` 置 1，再投递 `new_connection` 并 `SEM_WAIT` 等线程完成（内存池分配 + `state=1`）才返回。**`run` 返回即队列完全就绪**，紧接着 `claw_profile_PostEvent` 不会因 `!Q->Mutex || Q->count==0` 被丢弃。
- `claw_profile_stop` 投递 `disconnect` 后同样 `SEM_WAIT(SemaphoreState)` 等线程完成（`Memory` 释放、`state=0`）才返回；所以 **`stop` 返回时 `pf->Memory == NULL`、`pf->state == 0`、`pf->Queue == NULL`**，该 profile 可安全地再次 `claw_profile_run`（会重新绑定新队列）。

⚠️ 正因同步阻塞 + 持锁，**不要在队列线程内部调用 run/stop**：工具回调（`claw_tool.tool`）与 `ChannelResponse`/`CleanUp` 都在队列线程上执行，其中调用 run/stop 会 `SEM_WAIT` 一个只能由该线程自己 `SEM_POST` 的信号量 → 死锁。run/stop 只应从用户线程（非队列线程）调用。

### 5.2 一轮对话状态机（ProcessRound，`src/Ccore.c`）

```
msg.type = user/tool/system → Claw_UpdatePool_user/system：HTTP POST（带整个上下文）→ parsers 解析 → claw_AddMsg(llm 消息)
msg.type = llm              → Claw_UpdatePool_tool：有 llm_toolcall → 执行工具 → claw_AddMsg(tool 消息)
                              否则 → state=END 结束本轮
```

`claw_round_state` 决定继续/退出：`OK` 与 `ToolOutput` 继续循环，其余（`END/NoInternet/NoMem/FalsePayload/ToolFalse/Unknown`）退出，并经 `ChannelResponse` 回传一段说明文字（出错时是 `[Failed when processing ...]`）。`system` 消息复用 user 路径。`OK` 分支累加 `pf->tokenin/tokenout` 并把 `msg.content` 回传给调用方。

### 5.3 消息内存池（CCoreMem）

**不是逐条 malloc**：`CcoreMem_Init` 预分配一块连续内存 `MemSize = CcoreMemPAGE(1024*10=10KB) × MemoryPage`（`MemoryPage` 下限由 `CcoreMem_Init` 兜底为 `CcoreMemReservedPage+1=3`）。

每条消息一个 **block**，紧凑顺序存储：

```
block = [metadata: 块内 nugget 数(1B) + 每个 nugget 的 name长度(1B) / value长度(4B, 大端)]
        + [nugget0.name + nugget0.value] + [nugget1...] ...
```

block 元信息用链表式 `CcoreMemChunk`（每 chunk `CcoreMemChunkCap=40` 个 `CcoreMemBlock`）管理。关键操作：

- `AddBlock`：空间不足时自动删最旧 block（`RemoveBlock_(ctx,0,1)`）腾位；单个 value 超过池大小或元数据区装不下则失败
- `RemoveBlock`：**惰性删除**（type 置 0、`RemvCount++`），攒满 `CcoreMemAutoDeletion=21` 才触发 `CcoreMem_Compact`（搬移压缩 + 回收空 chunk）
- `GetBlock`：读回 nugget 数组；`claw_GetMsg` 据此还原 `claw_msg`
- `GetPosition`：按索引定位 block，带 `ctx->cache` 迭代缓存

`claw_msg` ↔ 内存池通过 `claw_AddMsg`/`claw_GetMsg` 完成：把字段映射成 `CcoreMemNugget`（`{memberName, memberPtr, size}`）序列化写入/读回。`claw_AddMsg` 末尾若 `UseCount >= MaxMessage` 会触发 `Claw_CleanUp(pf, 0x01)` 删最早一轮。llm 消息的 nugget：`msg`（content）、`llmtoolcall`（可选）、`llmreasoning`（可选，存响应的 `reasoning_content`；`claw_GetMsg` 读回 `llm.llm_reasoning`）。

⚠️ **user_img 只存指针引用，不复制数据**：`claw_AddMsg` 对 user 消息的 `userimg` nugget 存一个 `{ uintptr_t 地址; char 标志位 }` 小结构，**标志位初始值 = 2**（注释 "one for GetSize one for Building"）。`claw_GetMsg` 读回时标志位非 0 → `user.user_img=(char*)地址` 并**把标志位减 1（读即消费）**；为 0 → NULL。因此调用方须在发送完成前保活 base64 内存；标志位为 2 正好覆盖 JsonBuilder 的"GetSize 先遍历一遍、Build 再遍历一遍"两遍 `claw_GetMsg`，两遍都能读到图片，第二遍读完后归 0。

### 5.4 LLM HTTP 通信（httphandler.c）

- Provider 元数据由 `ClawProvider` 表（`src/Ccoredata.c`）提供：`chat_url` 决定 POST 地址，`models_url`/`balance_url` 决定 GET 地址。API key 统一放 `Authorization: Bearer`（不支持 Anthropic `x-api-key` / Gemini `?key=`）。
- 请求体**不整体 malloc**：`curl_read`（`CURLOPT_READFUNCTION`）调 `Claw_Util_JsonBuilder_Build` 按字节流式填充发送缓冲；`Claw_Utils_JsonBuilder_GetSize` 先用同一套段遍历算总长（`CURLOPT_POSTFIELDSIZE_LARGE`）。`Claw_JsonBuilder_t` 只有固定大小状态字段 + `numscratch[64]`，无柔性数组。
- 响应用 `curl_write` 动态 realloc 收集，`*response` 返回完整 body（所有权交调用方 free）。
- `pf->ResourceOption`：`ClawDedicated` → `calloc` 独立缓冲、不加锁；`ClawShared` → 复用文件级静态 `header_buffer` + `Mutex3` 串行化。
- `claw_util_Httppost(pf, stream_payload, raw_payload, &response)` 同时支持两种请求体：`stream_payload != NULL` 时走 `JsonBuilder` 流式生成（函数内部设置 `pf` 并 `GetSize`）；`stream_payload == NULL` 时直接 POST `raw_payload`，`raw_payload` 为 NULL/空串则发送 `"{}"`。这样命令错误解释等一次性请求只需传 `NULL, body` 即可复用同一套 provider `chat_url`/Bearer 鉴权/`ClawShared` 锁逻辑，不触碰 `pf->Memory`。
- ESP32 分支用 `esp_http_client`（流式发送请求体、动态收集响应、可选 `CLAW_ESP_SKIP_TLS_VERIFY` 跳过证书校验），保持相同的 `ClawDedicated`/`ClawShared` 语义。

### 5.5 请求 JSON 构建（JsonBuilder.c）

拼 OpenAI 兼容请求：参数（`max_tokens/model/temperature/top_p/tool_choice/reasoning_effort/stream`）+ 第一条 `system`（SystemPrompt）+ 内存池全部消息 + 已启用 toolkit 的 function 定义（无 toolkit 时输出 `"tools":[]`）。user 消息支持多模态（文本 + `image_url`）。

⚠️ `reasoning_content` 回传：`parsers.c` 解析响应的 `reasoning_content`（`null` 时保持 NULL，字符串会 `claw_json_unescape`），`claw_AddMsg` 存入内存池（`llmreasoning`），`JsonBuilder` 对**有该字段的 assistant 消息**同时输出 `"reasoning_content":"..."`（转义）。这是 DeepSeek thinking mode 的硬要求：在 tool-calling 链中若 assistant 历史消息缺少 `reasoning_content`，服务端会返回 `The reasoning_content in the thinking mode must be passed back to the API.`（与消息角色/是否 system 触发无关）。无 reasoning 的消息不会多出该字段。`filesystem.c` 的 chat 保存/加载本来就会读写 `llm_reasoning`。

⚠️ 两个可选参数按条件省略（xAI 等严格服务端会拒绝非法/多余字段，见 §9）：

- `tool_choice`：仅当 `ToolkitCount != 0`（有启用工具包、`tools` 非空）时才发送，否则 xAI 报 `A tool_choice was set on the request but no tools were specified.`。
- `reasoning_effort`：`ReasoningEffort` 0（默认）不发送（用模型默认，"none" 对 xAI grok-4.5/4.6/4.7 非法）；1→`low`；2/3→`high`（"max" 非法，映射为跨 provider 通用的最高合法值）。

实现是"段"式流式：每个 block 拆成若干 segment（字面量/字段指针/小数值），`Build` 按字节 `memcpy`、用 `state.seg`+`state.seg_off` 跨多次 `curl_read` 推进，单个超大字段（如 base64 图片）无需整块塞进一次缓冲。`parser_state_tool_start` 输出 `],"tools":[`，首个工具（`AtKit==0 && AtTool==0`）无前导逗号。

⚠️ `stream` 会写进请求，但 httphandler 始终按**完整 JSON** 收集响应，无 SSE 分片解析；`stream=true` 且服务端真以 SSE 返回时 `parsers.c` 会解析失败。当前 `main.c` 用 `stream=0`。

⚠️ 图片引用计数（见 §5.3）：`user_img` 标志位初始值 = 2，`GetSize` 与 `Build` 两遍 `claw_GetMsg` 各消费一次，两遍都能读到图片段、`Content-Length` 与实际 body 一致，多模态请求可正常发出图片。

### 5.6 响应解析（parsers.c）

- `claw_util_llm_parser`：用 `jsmn` 扫 token，按 key（`content/reasoning_content/tool_calls/finish_reason/prompt_tokens/completion_tokens`）提取，**就地 `payload[value->end]='\0'` 截断取子串**（不复制）。返回指针指向入参 payload 内部，生命周期 = payload 存活期（`ProcessRound` 中 `RawData` 本轮结束才 free，随后 `claw_AddMsg` 已拷入内存池，安全）。受 `Mutex2` 保护（共享 `tokens[]`）。
- `claw_util_model_parser`：**cJSON** 解析（不再用 jsmn、不锁 `Mutex2`）：根节点可为数组或对象（对象依次取 `data`、`models` 数组）；每项按 `id`（缺失/空/非字符串时回退 `name`）取非空模型名（heap 分配，用 `claw_util_model_free` 释放），按 `context_length`→`context_window` 取 `WindowSize`（number 或数字字符串）。**Modality 自动探测**（不限于方言，按优先级取第一个有结果的来源：`architecture.input_modalities`/`output_modalities` 数组 → 顶层 `input_modalities`/`output_modalities` 数组 → `architecture.modality` 或顶层 `modality` 字符串如 `"text+image->text"`，识别 `text`/`image`）；都没有则默认 `INPUT_TEXT|OUTPUT_TEXT`。成功返回条数（最多 `max`，空数组返回 0）；解析失败返回 -1 且回滚本次已分配的 name。
- `claw_util_balance_parser`：**cJSON**，每个 dialect 一个独立小函数（DeepSeek 读 `is_available` + `balance_infos[0].{currency,total_balance,granted_balance,topped_up_balance}`；OpenRouter credits 读 `data.{total_credits,total_usage}`；SiliconFlow 读 `data.{totalBalance,balance,chargeBalance}`（CNY）；Moonshot 读 `data.{available_balance,voucher_balance,cash_balance}`（CNY）），数值兼容 number 与数字字符串，归一化为 `ClawBalance`；未知 dialect/结构不符/JSON 非法返回 `ClawError`。新增 dialect 时只需加枚举 + 一个 parser 函数 + `claw_util_balance_parser` 里的一个 `case`。

### 5.7 工具执行（Toolexecutor.c）

`claw_util_toolexecute(pf, msg)`：cJSON 解析 `msg->llm.llm_toolcall`（数组或 `tool_calls` 字段）→ 遍历每个 call → 取 `function.name/arguments` 与 `id` → 在 profile 已启用 toolkit 中按 name 查 `claw_tool` → 解析 arguments 到 `claw_toolparameter[]`（最多 `TOOLPARAMMAX=7`）→ 调 `tool->tool(pf, params, num, output, limit)` → `claw_AddMsg(pf, msg)` 把 tool 结果写回内存池。找不到工具/参数非法时输出 `[Failed On this tool]: ...`，但**仍会 AddMsg**（除非解析彻底失败）。`msg->content` 按 `ResourceOption` 用 `calloc` 或静态 `ToolOutPut`（+`Mutex4`）。`params[]` 复用，每次 tool call 开始前 `memset` 清零，避免残留上一次调用的 `valuestring`/`Name` 指针。

⚠️ **工具输出的 UTF-8 安全**：工具回调按字节预算截断输出时可能切在多字节 UTF-8 字符中间，非法字节进入 JSON 会让服务器拒绝请求。`JsonEscape.c` 新增 `claw_utf8_sanitize(char* s)`（就地清理：丢弃末尾不完整序列、中间非法字节替换为 `?`）与 `claw_utf8_valid_len(s, max_bytes)`（取不切字符的最长前缀），均在 `ccoreUtils.h` 声明为 `CCORE_API`。`Toolexecutor.c` 在调用工具前清空并保证末尾 NUL，调用后在 `claw_AddMsg` 前统一对 `msg->content` 调用 `claw_utf8_sanitize`（兜底）；工具源头也做了清理：`bash.c` 截断输出后调用 `claw_utf8_sanitize`，`scheduler.c` 的 `sched_out_cat` 在 `vsnprintf` 后调用。

### 5.8 持久化（filesystem.c）

profile 与 chat 的 list/save/load/delete，全部 cJSON。数据根目录（`Root`）解析顺序：**优先 `pf->Root`（调用方管理，允许按用户/租户隔离数据目录，适合服务器）**；`pf->Root` 为 NULL/空串时回退到环境变量默认：

- Linux：`$CLAW_DATA_DIR` → `$XDG_DATA_HOME/claw` → `$HOME/.local/share/claw` → `.claw`
- Windows：`$CLAW_DATA_DIR` → `%LOCALAPPDATA%/claw` → `%USERPROFILE%/.claw` → `.claw`
- ESP32：`/claw`（littlefs，partition_label="storage"）

文件布局：`<Root>/<ID>/Profile`（配置参数 JSON）、`<Root>/<ID>/agent.md`（SystemPrompt）、`<Root>/<ID>/<tag>.chat`（会话）；`<Root>/<ID>/image/`、`<Root>/<ID>/work/` 为预留目录（见 `filesystem.txt`）。**Profile 与 Prompt 已分离**：`claw_fs_prompt_path` 生成 `agent.md` 路径，`save profile` 先写 `Profile`（不含 prompt）再写 `agent.md`（`SystemPrompt` 为空时写 `CLAW_PROMPT_DEFAULT`），`load profile` 先读 `Profile` 再读 `agent.md` 回填 `pf->parameter.SystemPrompt`。`list profile` 列 `<Root>` 下的目录名（即 profile ID），`list chat` 列 `<Root>/<ID>` 下 `.chat` 文件并去掉扩展名。`save chat` 的 `tag` 会做合法性校验（拒绝 `/`、`\`、`:`、`.`/`..` 与 Windows 保留字符），防止路径穿越出 `Root`。目录枚举用平台宏屏蔽 POSIX(`opendir/readdir`)/Windows(`FindFirstFileA/FindNextFileA`) 差异（Windows 用 `dwFileAttributes` 判目录，POSIX 用 `stat`）。`load chat` 会 `CcoreMem_DeInit(pf->Memory,0)`（只重置不 free）后重建；图片是一次性数据，`save` 时标志位为 0 自然跳过、`load` 不恢复历史图片。7 个 `claw_util_file_*` 函数都用文件级静态缓冲 + `Mutex5` 串行（避免大数组撑爆小栈）。`Root` 由调用方保活、库不 free。

**自动删除最旧文件**：`save chat` 成功后对 `<Root>/<ID>` 的 `.chat` 按文件名升序修剪；`image/`、`work/` 预留 path builder（`claw_util_file_image_dir`/`claw_util_file_work_dir`），后续写文件后可调 `claw_fs_prune_oldest(dir, ext, keep)`。文件名约定用 `claw_time_prefix` 时间前缀；单文件夹上限宏 `CLAW_FS_MAX_ITEMS_PER_DIR`（默认 32，须 < `CLAW_FS_MAX_ENTRIES`=64）。

## 6. 命令系统（Claw_Command，`src/CcoreCommands.c`）

命令以可选 `/` 开头，空格分词（最多 `parametermax=5` 参数、每个 ≤80 字节），输出写入静态 `ClawCommand.Output`（`CommandOutputmax=1024*3=3072`）返回。命令表：

- `/help`
- `/toolkit ls | on <name> | off <name>`
- `/model ls`（`/model list`、`/fetch` 为兼容别名）：按当前 provider 方言**每次现场拉取**模型列表并打印，打印完立即 `free`，不做任何全局缓存；无参数 `/model` 仅打印当前 provider/model/models API 信息
- `/balance [raw]`：查当前 provider 余额并按方言格式化；`raw` 输出原始 JSON
- `/profile status | set <opt> <v> | ls | save | load`（`set` 支持 `MaxTokens/MaxMessage/Topp/Temperature/ToolMode/ReasoningEft/Api/Model/Provider/Prompt/MemoryPage`；`Provider` 接受 1-based 索引或 provider 名）
- `/context ls | save <tag> | load <n> | delete <n> | compact | clean | reverse | show [from <n> | <n>]`（`show` 一行摘要：`ctx[ID] N msgs ... | S/U/L/T 计数 | rm 待删 | tok`，每条一行 `序号 类型字母 字节数 预览 [img] [tc=字节] [id=前12..]`，空白折叠为单空格，最多显示到 `CommandOutputmax` 并附 `... +N more`；`from` 为 1-based 起始消息序号，越界/非整数直接输出错误）

模型列表由 `CcoreCommands.c::cmd_model_fetch` 现场拉取（`Mutex1` 串行化命令），单次最多解析 `CLAW_MAX_FETCHED_MODELS` 条（Linux/Windows 64、ESP32 16），打印后即 `claw_util_model_free` + `free`。

⚠️ `Claw_Command` 返回指针指向全局静态 `ClawCommand.Output`。`Mutex1` 现在由 `Claw_Command` 内部 `MUTEX_LOCK`，但**不在函数内解锁**：`ClawQueueLoop` 的 `claw_event_UserCommand` 分支在 `ChannelResponse(Whom, ID, output)` 完成后才 `MUTEX_UNLOCK(ClawMutex1)`（`Ccore.c` 中 `extern GeneralMutex ClawMutex1`）。这样回调读取 `Output` 期间锁一直持有，不会被其他命令覆盖；`Claw_Command` 返回 NULL/未知命令时同样保持持锁，队列分支照样解锁。宿主若绕过事件队列**直接调用 `Claw_Command`**，必须在用完返回指针后自行 `MUTEX_UNLOCK(ClawMutex1)`，否则后续命令/回调会一直阻塞。`compact` 会临时加一条总结 user 消息、强制 `tool_choice=0` 调 LLM 总结，成功后 `CcoreMem_DeInit(...,0)` 重置并写入总结前后两条消息，失败则 `Claw_CleanUp` 删最后一段。

## 7. 一次完整调用链路（示例 app/main.c）

1. 栈上声明 `claw_profile pro1 = {...}`（指定初始化器，未列字段自动清零，`Memory/Queue=NULL`）
2. `toolkit_files_register()` 注册示例工具包
3. `claw_profile_run(&pro1, NULL, ClawDedicated)`：在队列线程内分配 `Memory`、建专属队列线程
4. 构造 `claw_event{type=UserRound, payload=..., Img=..., ChannelResponse=Responder1, CleanUp=Cleaner1,Whom=.. ...}`，`claw_profile_PostEvent` 投递 → 队列线程醒来 → `ProcessRound` → 每段回复经 `Responder1` 打印
5. `claw_profile_stop(&pro1)`：投递 `disconnect` 并同步等待队列线程释放运行时（返回时 `Memory` 已释放、`pf->Queue` 已置 NULL），见 §5.1

`main.c` 还演示了：多 profile 共享同一队列（`claw_profile_run(&pro2, pro1.Queue, ...)`）、`/` 前缀命令（`/profile status`、`/context save`）、`claw_profile_enable_toolkit(&pro1, "Filemanager")`。

## 8. 全局锁与并发

7 个全局 `GeneralMutex`（`src/Ccoredata.c` 定义，各模块惰性 `MUTEX_CREATE`）：

| 锁 | 用途 | 使用者 |
|---|---|---|
| `Mutex1` | 命令串行化（含 `ClawCommand.Output`） | CcoreCommands.c（`Claw_Command` 内加锁）/ Ccore.c（`UserCommand` 的 `ChannelResponse` 后解锁） |
| `Mutex2` | `claw_util_llm_parser` 的共享 jsmn token 缓冲（model/balance 已改 cJSON，不再使用） | parsers.c |
| `Mutex3` | HTTP 共享 header/收发缓冲（`ClawShared` 模式） | httphandler.c |
| `Mutex4` | 工具输出静态缓冲 `ToolOutPut`（`ClawShared`） | Toolexecutor.c |
| `Mutex5` | 文件系统静态缓冲 | filesystem.c |
| `Mutex6` | toolkit 全局/ profile 注册表 | Ccoretoolkit.c |
| `Mutex7` | `claw_profile_run`/`claw_profile_stop` 的队列管理 | Ccore.c |

粒度较粗：`ClawShared` 模式下 HTTP 与工具执行全程持锁，多 profile 实际串行。跨平台封装见 `ccoreUtils.h` 的 `PLATFORM_MACRO` 块（Linux=pthread、Windows=Win32、ESP32=FreeRTOS）。

## 9. 已知缺陷 / 注意点（改代码前先看）

1. ✅ 已解决（勿再当缺陷）——旧版"run 后立即 PostEvent 被丢弃 / stop 无完成握手 / 立即重跑段错误"的竞态已不存在：run/stop 现为同步阻塞 + `Mutex7` 全程持锁，队列锁/信号量在起线程前创建，`run` 等 `count==1` 与 `new_connection` 完成、`stop` 等 `disconnect` 完成才返回（见 §5.1）。唯一要遵守的约束：**run/stop 不可在队列线程内（工具回调、`ChannelResponse`/`CleanUp`）调用**，否则自等信号量死锁。
2. ✅ 已修复（勿再当缺陷）——`disconnect` 分支现在 `free(pf->parameter.SystemPrompt)` 并置 NULL，stop 会释放 `/profile set Prompt` 与 profile load 分配的 heap 内存。
3. ✅ 不影响（勿再当缺陷）——`user_img` 标志位初始值 = 2（"one for GetSize one for Building"），`GetSize`/`Build` 两遍 `claw_GetMsg` 各消费一次，两遍都能读到图片段，多模态请求正常（§5.3/§5.5）。
4. **`stream=true` 无 SSE 解析**：请求写 `stream` 但响应按完整 JSON 收集，语义不一致（`ccoreAPI.h` 已标注 "leave constant False"）。
5. ✅ 已在队列线程内检查（勿再当缺陷）——`new_connection` 分支里 `calloc` + `CcoreMem_Init` 之后检查 `!pf->Memory || !pf->Memory->Mem`，成功才置 `pf->state=1`；调用方以 `pf->state` 判断该 profile 是否初始化成功。
6. ✅ 已修复（勿再当缺陷）——`/profile set` 现在要求 `argc>=3`
7. **模型列表/余额只用当前 profile 的一份 `llm.api`**：没有 per-provider key。
8. **`main.c` 硬编码 API key、`Img` 传二进制**：仅演示代码，不改。
9. **`Claw_Command` 输出是全局静态缓冲，且 `Mutex1` 现由调用方在 response 之后解锁**：`Claw_Command` 内部加锁但不再解锁，`Ccore.c` 的 `claw_event_UserCommand` 分支在 `ChannelResponse` 后才 `MUTEX_UNLOCK(ClawMutex1)`；返回指针需在解锁前用完/拷贝（通过事件队列调用时由队列循环保证）。直接调用 `Claw_Command` 的宿主必须自己解锁 `ClawMutex1`。
10. **ESP32 由 ESP-IDF 组件系统构建**，根 `CMakeLists.txt` 的 ESP32 分支不配 include/链接，仅设宏与输出路径；平台相关路径依赖环境（`CLAW_FS_ROOT`/`STORAGE_LABLE` 等）。
11. ✅ 已修复/已变更（勿再当缺陷）——xAI 接入相关（见 §4.1/§5.5）：
    - `llm.api` 已从固定数组改为 **`char*` 指针**（`strdup`/`free` 管理），不再有长度截断（原 50/120 问题作废）；
    - **XAI 已加入内置 provider 表（下标 5）**，端点 `https://api.grok.com/v1/chat/completions`（`/v1/models` 返回 OpenAI 风格 `data[]`，方言 `CLAW_MODELS_OPENAI`，无余额接口）；注意 `ccoreAPI.h` 尚无 `CLAW_PROVIDER_XAI` 宏；
    - `tool_choice` 无工具包时省略、`reasoning_effort` 0 档省略且 3 档映射 `high`（否则 xAI 返回 400）。
    - ⚠️ 遗留注意：`httphandler.c`/`/profile status` 访问 `pf->llm.api[0]` 未判 NULL，`disconnect` 也不 free `llm.api`（见 §4.1）。
12. **工具回调签名已变更**：`void (*tool)(void* pf, claw_toolparameter* params, unsigned int num, char* output, unsigned int limit)`，首参数为所属 `claw_profile*`（以 `void*` 传出），自定义工具需同步签名。

## 10. 快速定位索引

- 消息怎么存/取 → `src/CcoreMem.c` + `src/Ccore.c::claw_AddMsg/claw_GetMsg`
- 一轮对话怎么推进 → `src/Ccore.c::ProcessRound` + `Claw_UpdatePool_*`
- 请求体怎么拼 → `src/utils/JsonBuilder.c`
- 响应怎么解析 → `src/utils/parsers.c`
- provider 能力/方言怎么声明 → `src/Ccoredata.c` + `include/ccoreUtils.h::ClawProvider`
- 模型列表/余额怎么查 → `src/CcoreCommands.c::cmd_model/cmd_balance` + `src/utils/parsers.c`
- 工具怎么被调用 → `src/utils/Toolexecutor.c`
- 工具包怎么注册/挂载/assign → `src/Ccoretoolkit.c`
- 命令怎么加 → `src/CcoreCommands.c::CommandTable`
- 配置/会话怎么落地 → `src/utils/filesystem.c`
- 平台怎么适配 → `include/ccoreUtils.h` 宏分支 + `CMakeLists.txt`
- 时间戳前缀 → `src/utils/timestamp.c::claw_time_prefix`（声明/`CLAW_TIMESTAMP_MAX` 在 `include/ccoreUtils.h`）
