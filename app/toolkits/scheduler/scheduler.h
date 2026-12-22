#ifndef CLAW_CORE_TOOLKITS_SCHEDULER_H
#define CLAW_CORE_TOOLKITS_SCHEDULER_H

/* 注册 "Scheduler" 工具组：启动后台调度线程 + 初始化线程锁 + 注册工具。
   返回 ClawOK / ClawError。可跨平台（使用 ccoreUtils.h 的平台线程/锁宏）。 */
char toolkit_scheduler_register(void);

/* 到期触发回调：由宿主注入，在调度线程上调用。
   典型实现：把 task_text 作为 claw_event_SystemRound 投递给对应 profile 的队列，
   并自行设置 Whom / ChannelResponse（参考 app/main.c 的 SchedulerTrigger）。 */
typedef void (*sched_trigger_fn)(void* pf, const char* task_text);
void scheduler_set_trigger(sched_trigger_fn fn);

/* 清空某个 profile 的全部定时任务。profile 停止/销毁前调用，避免留下悬空 profile 指针。 */
void scheduler_clear(void* pf);

/* 停止后台调度线程并清空所有任务（进程退出或测试清理时调用）。 */
void toolkit_scheduler_shutdown(void);

#endif /* CLAW_CORE_TOOLKITS_SCHEDULER_H */
