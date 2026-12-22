#include <ccoreUtils.h>
#include <time.h>
#include <stdio.h>

char* claw_time_prefix(char* buf, unsigned int size){
    if (!buf || size < CLAW_TIMESTAMP_MAX) return NULL;
    long long t = (long long)time(NULL);
    if (t <= 0){
        static unsigned long long seq = 0;
        t = (long long)(++seq);
    }
    snprintf(buf, size, "%013lld", t);
    return buf;
}
