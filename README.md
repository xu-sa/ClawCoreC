# ClawCore (ClawCoreC)

A cross-platform LLM agent runtime library written in pure C — a shared library
(`libClawCore.so` / `ClawCore.dll`) for building conversational agents that call
local tools, with a custom message memory pool designed for small-memory and
embedded targets (Linux, Windows, ESP32/FreeRTOS).

用纯 C 编写的跨平台 LLM Agent 运行时库（共享库 `libClawCore.so`）。上层可为每个
对话创建独立的 `claw_profile`，对接 OpenAI 兼容的 LLM 服务，完成多轮对话、本地
工具调用、上下文记忆管理与会话持久化。设计目标是内存可控、无堆碎片，可运行在
Linux、Windows 以及 ESP32 / FreeRTOS 等嵌入式平台。

---

## English

### Features

- **Multi-profile conversations** — each `claw_profile` is an independent dialogue
  context (own memory pool, tools, parameters and optional data root), and multiple
  profiles can share one event-queue worker thread.
- **Event-driven execution** — work is posted as `claw_event` items (`UserRound`,
  `SystemRound`, `UserCommand`, `new_connection`, `disconnect`) and processed
  asynchronously by a queue thread; replies are delivered through a host callback
  (`ChannelResponse`).
- **OpenAI-compatible providers** — built-in provider table with six providers
  (DeepSeek, OpenAI, OpenRouter, SiliconFlow, Moonshot, xAI), each describing its
  chat / models / balance endpoints and capability flags.
- **Local tool calling** — register or attach `claw_toolkit`s to a profile; the
  library parses `tool_calls`, executes tools, and writes results back into context.
  Includes example toolkits: `Bash` and `FileEdit` (path-sandboxed, Linux-only) and a
  cross-platform `Scheduler`.
- **Custom message memory pool** — messages are compactly stored in a pre-allocated
  page pool (`MemoryPage` × 10 KB) instead of one `malloc` per message, with lazy
  deletion/compaction and automatic trimming by `MaxMessage`.
- **Streaming JSON request builder** — request bodies are assembled on the fly (no
  whole-request allocation), including system prompt, full context, tool schemas and
  optional multimodal (image) user messages. `reasoning_content` is passed back for
  thinking-mode models.
- **Runtime commands** — `/help`, `/toolkit`, `/model`, `/balance`, `/profile`,
  `/context` for inspecting and editing a session (models, balance, parameters,
  context save/load/compact, etc.).
- **Persistence** — profile configuration and chat sessions are stored as JSON (plus
  a separate `agent.md` for the system prompt) under a configurable data root.
- **Cross-platform** — Linux (libcurl + pthread), Windows (static libcurl + Win32),
  and ESP32 (ESP-IDF `esp_http_client`, FreeRTOS, littlefs) through a single
  platform macro layer.

### Quick start (Linux)

```sh
cmake -B build -G Ninja
cmake --build build
```

Artifacts are placed in `output/linux/`:

- `output/linux/lib/libClawCore.so` — main library
- `output/linux/bin/ClawCoreTest` — example program (`app/main.c`)

Platform selection is done with environment variables before configuring:
`TOOLCHAIN_WINDOWS=1` for Windows, `TOOLCHAIN_ESP32=1` for ESP32 (ESP-IDF component
build), unset for Linux. Switch platforms only after clearing `build/`.

### Minimal usage

```c
#include <ccoreAPI.h>
#include <ccoreUtils.h>

void on_reply(void* whom, unsigned int id, char* out) { printf("[%u] %s\n", id, out); }

int main(void) {
    claw_profile pf = { .ID = 1, .llm.api = "<your-api-key>", .llm.model = "deepseek-chat" };
    claw_profile_run(&pf, NULL, ClawDedicated);   // start profile + its queue thread

    claw_event evt = { .type = claw_event_UserRound,
                       .payload = "Hello!", .ChannelResponse = on_reply };
    claw_profile_PostEvent(&pf, &evt);            // queue -> LLM -> callback

    claw_profile_stop(&pf);                       // synchronous teardown
}
```

See `app/main.c` for a fuller example with multiple profiles, commands, toolkits
and the scheduler trigger.

### Documentation

Detailed architecture, data model, concurrency rules and known caveats are described
in [`AGENTS.md`](AGENTS.md).

---

## 中文

### 功能概览

- **多 Profile 对话**：每个 `claw_profile` 是一个独立会话上下文（独立消息内存池、
  工具集、参数与可选数据根目录），多个 profile 可共享同一个事件队列线程。
- **事件驱动执行**：以 `claw_event`（`UserRound` / `SystemRound` / `UserCommand` /
  `new_connection` / `disconnect`）投递工作，由队列线程异步处理，结果通过宿主回调
  `ChannelResponse` 返回。
- **OpenAI 兼容服务商**：内置 6 家 provider（DeepSeek、OpenAI、OpenRouter、
  SiliconFlow、Moonshot、xAI），各自声明对话/模型列表/余额接口与能力方言。
- **本地工具调用**：支持注册/挂载 `claw_toolkit`，自动解析 `tool_calls`、执行工具并把
  结果写回上下文。附带示例工具包：`Bash`、`FileEdit`（路径沙箱限制，Linux）与跨平台的
  `Scheduler`（定时任务）。
- **自定义消息内存池**：消息紧凑地存放在预分配内存页（`MemoryPage` × 10 KB）中，
  而非逐条 `malloc`；支持惰性删除/压缩与按 `MaxMessage` 自动清理旧消息。
- **流式 JSON 请求构造**：请求体按字节流式拼装（不整体分配），包含系统提示词、完整
  上下文、工具 schema 以及可选的多模态（图片）用户消息；thinking 模式下自动回传
  `reasoning_content`。
- **运行时命令**：`/help`、`/toolkit`、`/model`、`/balance`、`/profile`、`/context`，
  可用于查看模型列表与余额、修改参数、保存/加载/压缩上下文等。
- **持久化**：Profile 配置与会话以 JSON 保存（SystemPrompt 单独存为 `agent.md`），
  数据根目录可配置，便于按用户/租户隔离。
- **跨平台**：Linux（libcurl + pthread）、Windows（静态 libcurl + Win32）、ESP32
  （ESP-IDF `esp_http_client`、FreeRTOS、littlefs），通过统一的平台宏层适配。

### 快速开始（Linux）

```sh
cmake -B build -G Ninja
cmake --build build
```

产物位于 `output/linux/`：

- `output/linux/lib/libClawCore.so` —— 主库
- `output/linux/bin/ClawCoreTest` —— 示例程序（`app/main.c`）

平台由环境变量选择：`TOOLCHAIN_WINDOWS=1`（Windows）、`TOOLCHAIN_ESP32=1`
（ESP32，走 ESP-IDF 组件系统）、不设置则默认 Linux。切换平台前需清理 `build/`。

### 最小示例

```c
#include <ccoreAPI.h>
#include <ccoreUtils.h>

void on_reply(void* whom, unsigned int id, char* out) { printf("[%u] %s\n", id, out); }

int main(void) {
    claw_profile pf = { .ID = 1, .llm.api = "<your-api-key>", .llm.model = "deepseek-chat" };
    claw_profile_run(&pf, NULL, ClawDedicated);   // 启动 profile 与队列线程

    claw_event evt = { .type = claw_event_UserRound,
                       .payload = "你好！", .ChannelResponse = on_reply };
    claw_profile_PostEvent(&pf, &evt);            // 队列 -> LLM -> 回调

    claw_profile_stop(&pf);                       // 同步停止并释放运行时
}
```

更多用法（多 profile、命令、工具包、Scheduler 触发）见 `app/main.c`。

### 更多文档

架构、数据模型、并发约束与已知注意事项详见 [`AGENTS.md`](AGENTS.md)。

---

## License

GPL-3.0 — see [`LICENSE`](LICENSE).
