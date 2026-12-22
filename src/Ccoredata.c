#include <ccoreUtils.h>
GeneralMutex ClawMutex1;//command
GeneralMutex ClawMutex2;//parser
GeneralMutex ClawMutex3;//httphandler
GeneralMutex ClawMutex4;//toolexecutor
GeneralMutex ClawMutex5;//filesystem
GeneralMutex ClawMutex6;//toolkit
GeneralMutex ClawMutex7;//ccore
/*
 * Provider table.  Keep the original three providers at indexes 0..2:
 * profile files persist the numeric index.
 *
 * Only OpenAI-compatible /chat/completions endpoints belong here.
 * Anthropic/Gemini native protocols need a request/response adapter and
 * are intentionally not listed.
 */
const ClawProvider ClawLLMProviders[]={
    {
        "DeepSeek",
        "https://api.deepseek.com/v1/chat/completions",
        "https://api.deepseek.com/models",
        "https://api.deepseek.com/user/balance",
        CLAW_CAP_MODELS|CLAW_CAP_BALANCE,
        CLAW_MODELS_OPENAI, CLAW_BALANCE_DEEPSEEK
    },
    {
        "OpenAI",
        "https://api.openai.com/v1/chat/completions",
        "https://api.openai.com/v1/models",
        NULL,
        CLAW_CAP_MODELS,
        CLAW_MODELS_OPENAI, CLAW_BALANCE_UNSUPPORTED
    },
    {
        "OpenRouter",
        "https://openrouter.ai/api/v1/chat/completions",
        "https://openrouter.ai/api/v1/models",
        "https://openrouter.ai/api/v1/credits",
        CLAW_CAP_MODELS|CLAW_CAP_BALANCE,
        CLAW_MODELS_OPENROUTER, CLAW_BALANCE_OPENROUTER_CREDITS
    },
    {
        "SiliconFlow",
        "https://api.siliconflow.cn/v1/chat/completions",
        "https://api.siliconflow.cn/v1/models",
        "https://api.siliconflow.cn/v1/user/info",
        CLAW_CAP_MODELS|CLAW_CAP_BALANCE,
        CLAW_MODELS_OPENAI, CLAW_BALANCE_SILICONFLOW
    },
    {
        "Moonshot",
        "https://api.moonshot.cn/v1/chat/completions",
        "https://api.moonshot.cn/v1/models",
        "https://api.moonshot.cn/v1/users/me/balance",
        CLAW_CAP_MODELS|CLAW_CAP_BALANCE,
        CLAW_MODELS_OPENAI, CLAW_BALANCE_MOONSHOT
    },
    {
        "XAI",
        "https://api.grok.com/v1/chat/completions",
        "https://api.grok.com/v1/models",
        NULL,
        CLAW_CAP_MODELS,
        CLAW_MODELS_OPENAI, CLAW_BALANCE_UNSUPPORTED
    },
    {0}
};

unsigned char claw_provider_count(void)
{
    unsigned char n=0;
    while(ClawLLMProviders[n].name)n++;
    return n;
}

const ClawProvider* claw_provider_get(unsigned char index)
{
    if(index>=claw_provider_count())return NULL;
    return &ClawLLMProviders[index];
}
