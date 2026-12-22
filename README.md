English | [简体中文](README.zh-CN.md)

# ClawCore (ClawCoreC)

A cross-platform LLM agent runtime library written in pure C — a shared library
(`libClawCore.so` / `ClawCore.dll`) for building conversational agents that call
local tools, with a custom message memory pool designed for small-memory and
embedded targets (Linux, Windows, ESP32/FreeRTOS).

---

## Features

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

## Quick start (Linux)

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

## Minimal usage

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

## Documentation

Detailed architecture, data model, concurrency rules and known caveats are described
in [`AGENTS.md`](AGENTS.md).

---

## License

GPL-3.0 — see [`LICENSE`](LICENSE).
