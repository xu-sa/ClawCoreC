#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ccoreUtils.h>

#ifndef CLAW_ESP32
#if defined(CLAW_WINDOWS)
#include <curl.h>
#else
#include <curl/curl.h>   
#endif
typedef Claw_JsonBuilder_t curl_read_t;
typedef struct 
{
    int cap;
    int len;
    char* data;
}curl_write_t;
static char header_buffer[1024]={0}; 
extern GeneralMutex ClawMutex3;
 
static size_t curl_read(char *ptr, size_t size, size_t nmemb, void *ud) {
    curl_read_t *u = ud;
    size_t cap = size * nmemb;//
    if (u->sent >= u->total) return 0; 
    size_t written = Claw_Util_JsonBuilder_Build(ptr, cap, u);
    // ClawPrint("payload:\n%s\n",ptr);
    u->sent += written;
    return written;
}

static size_t curl_write(void *contents, size_t size, size_t nmemb, void *userp) {
    size_t total = size * nmemb;
    curl_write_t *b = (curl_write_t*)userp;
    if (b->len + total + 1 > b->cap) {
        size_t ncap = b->cap ? b->cap : 256;
        while (ncap < b->len + total + 1) ncap <<= 1;
        char *nd = CLAW_REALLOC(b->data, ncap);
        if (!nd) return 0;
        b->data = nd;
        b->cap  = ncap;
    }
    memcpy(b->data + b->len, contents, total);
    b->len += total;
    b->data[b->len] = '\0';
    return total;
}

int claw_util_Httppost(claw_profile* pf, Claw_JsonBuilder_t* stream_payload,
                       const char* raw_payload, char** response) {
    if (!pf || !response) return -1;
    char Opt=pf->ResourceOption;
    *response=NULL;
    const char* raw = (!raw_payload || !raw_payload[0]) ? "{}" : raw_payload;
    curl_write_t A={0};
    curl_write_t* s=&A;
    CURL *curl = curl_easy_init();
    char* header_t=header_buffer;
    if(Opt==ClawDedicated)
    {
        header_t=CLAW_CALLOC(1,sizeof(char)*1024);
    }else{
        if(!ClawMutex3)MUTEX_CREATE(ClawMutex3);
        MUTEX_LOCK(ClawMutex3);
    }
    if (!curl) goto fail;
    if(Opt==ClawDedicated && !header_t){curl_easy_cleanup(curl);goto fail;}
    const ClawProvider* provider = claw_provider_get((unsigned char)pf->llm.Provider);
    if (!provider || !provider->chat_url) { curl_easy_cleanup(curl); goto fail; }
    if (stream_payload) {
        stream_payload->pf=pf;
        Claw_Utils_JsonBuilder_GetSize(stream_payload);
    }

    snprintf(header_t, 1024, "Authorization: Bearer %s",pf->llm.api ? pf->llm.api : "None");
    struct curl_slist* headers= curl_slist_append(NULL,header_t);
    headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, "Expect:");
    if (!headers) { curl_easy_cleanup(curl); goto fail; }

    curl_easy_setopt(curl, CURLOPT_URL, provider->chat_url);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    if (stream_payload) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE,(curl_off_t)stream_payload->total);
        curl_easy_setopt(curl, CURLOPT_READFUNCTION, curl_read);
        curl_easy_setopt(curl, CURLOPT_READDATA, stream_payload);
    } else {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE,(curl_off_t)strlen(raw));
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, raw);
    }
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, s);

    curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    *response=s->data;
    if(Opt==ClawDedicated){
        CLAW_FREE(header_t);
    }else MUTEX_UNLOCK(ClawMutex3);
    return (int)http_code;
fail:
    if(Opt==ClawDedicated){
        CLAW_FREE(header_t);
    }else MUTEX_UNLOCK(ClawMutex3);
    return -1;
}

int claw_util_Httpget(claw_profile* pf,const char *url, char **response) {
    char Opt=pf->ResourceOption;
    if(!response)return -1;
    *response=NULL;
    curl_write_t A={0};
    curl_write_t* s=&A;
    char* header_t=header_buffer;
    CURL *curl = curl_easy_init();
    if(Opt==ClawDedicated){
        header_t=CLAW_CALLOC(1,sizeof(char)*1024);
    }else{
        if(!ClawMutex3)MUTEX_CREATE(ClawMutex3);
        MUTEX_LOCK(ClawMutex3);
        // wt.data=NULL; wt.len=0; wt.cap=0;
    }
    if (!curl) goto fail;
    if (!url) { curl_easy_cleanup(curl); goto fail; }
    if(Opt==ClawDedicated && (!s||!header_t)){curl_easy_cleanup(curl);goto fail;}

    snprintf(header_t, 1024, "Authorization: Bearer %s",pf->llm.api ? pf->llm.api : "None");
    struct curl_slist *headers = curl_slist_append(NULL,header_t);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    if (headers) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, s);

    CURLcode rc = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        CLAW_FREE(s->data);
        s->data = NULL;
        http_code = -1;
    }
    *response=s->data;
    if(Opt==ClawDedicated){
        CLAW_FREE(header_t);
    }else MUTEX_UNLOCK(ClawMutex3);
    return (int)http_code;
fail:
    if(Opt==ClawDedicated){
        CLAW_FREE(header_t);
    }else MUTEX_UNLOCK(ClawMutex3);
    return -1;
}
#else

#include "esp_http_client.h"
#ifndef CLAW_ESP_SKIP_TLS_VERIFY
#include "esp_crt_bundle.h"
#endif

typedef struct {
    char* data;
    int   len;
    int   cap;
} esp_http_buf_t;
#define CLAW_HTTP_POST_BUFFER 1024

static char           esp_http_header_buffer[1024] = {0};
static char           esp_http_buffer[CLAW_HTTP_POST_BUFFER]={0};
extern GeneralMutex   ClawMutex3;

//rbuf -> esp_http_buf_t
static void esp_http_append(esp_http_buf_t* b, const char* src, int n) {
    if (n <= 0) return;
    if (b->len + n + 1 > b->cap) {
        int ncap = b->cap ? b->cap : 256;
        while (ncap < b->len + n + 1) ncap <<= 1;//Double each time
        char* nd = CLAW_REALLOC(b->data, ncap);
        if (!nd) return;                 /* 扩容失败：丢弃本段，尽量不崩 */
        b->data = nd;
        b->cap  = ncap;
    }
    memcpy(b->data + b->len, src, n);
    b->len += n;
    b->data[b->len] = '\0';
}

//TLS , HTTP Method , rx/tx buffer size
static esp_http_client_handle_t esp_http_new_client(const char* url,
                                                    esp_http_client_method_t method) {
    esp_http_client_config_t cfg = {0};
    cfg.url            = url;
    cfg.method         = method;
    cfg.timeout_ms     = 30000;
    cfg.buffer_size    = 1024;   /* 收包缓冲，节省 ESP32 内存 */
    cfg.buffer_size_tx = 512;    /* 发包缓冲 */
#ifndef CLAW_ESP_SKIP_TLS_VERIFY
    cfg.crt_bundle_attach = esp_crt_bundle_attach;   /* 内置 CA bundle 校验证书 */
#else
    cfg.skip_cert_common_name_check = true;          /* 不校验证书 */
#endif
    return esp_http_client_init(&cfg);
}

//JsonBuilder stream data to tx buffer (stream_payload already sized by GetSize)
static int esp_http_send_body(esp_http_client_handle_t client, Claw_JsonBuilder_t* jb,
                              char* chunk, unsigned int cksz) {
    if (!jb || !chunk) return -1;
    if (esp_http_client_open(client, (int)jb->total) != ESP_OK) return -1;

    while (jb->sent < jb->total) {
        unsigned int n = Claw_Util_JsonBuilder_Build(chunk, cksz, jb);
        if (n == 0) break;
        unsigned int off = 0;
        while (off < n) {
            int w = esp_http_client_write(client, chunk + off, (int)(n - off));
            if (w <= 0) return -1;
            off += (unsigned int)w;
        }
        jb->sent += n;
    }
    return 0;
}

//Send a fixed raw body from memory
static int esp_http_send_fixed(esp_http_client_handle_t client, const char* buf, size_t len) {
    if (esp_http_client_open(client, (int)len) != ESP_OK) return -1;
    size_t off = 0;
    while (off < len) {
        int w = esp_http_client_write(client, buf + off, (int)(len - off));
        if (w <= 0) return -1;
        off += (size_t)w;
    }
    return 0;
}

//rx buffer -> rbuf
static void esp_http_read_body(esp_http_client_handle_t client, esp_http_buf_t* out,char* rbuf,unsigned int bfsz) {
    int r;
    while ((r = esp_http_client_read(client, rbuf, bfsz)) > 0) {
        esp_http_append(out, rbuf, r);
    }
}

int claw_util_Httppost(claw_profile* pf, Claw_JsonBuilder_t* stream_payload,
                       const char* raw_payload, char** response) {
    if (!pf || !response) return -1;
    char            Opt  = pf->ResourceOption;
    esp_http_buf_t A={0};
    esp_http_buf_t* s    = &A;
    char*           header_t = esp_http_header_buffer;
    int             code = -1;
    char*           chunk=esp_http_buffer;
    const char*     raw = (!raw_payload || !raw_payload[0]) ? "{}" : raw_payload;
    *response=NULL;
    if (Opt == ClawDedicated) {
        header_t = CLAW_CALLOC(1, 1024);
        chunk=CLAW_CALLOC(1,CLAW_HTTP_POST_BUFFER);
        if (!chunk || !header_t) { CLAW_FREE(chunk); CLAW_FREE(header_t); return -1; }
    } else {
        if (!ClawMutex3) MUTEX_CREATE(ClawMutex3);
        MUTEX_LOCK(ClawMutex3);
    }
    if (stream_payload) {
        stream_payload->pf = pf;
        Claw_Utils_JsonBuilder_GetSize(stream_payload);
    }

    const ClawProvider* provider = claw_provider_get((unsigned char)pf->llm.Provider);
    esp_http_client_handle_t client = (provider && provider->chat_url)
        ? esp_http_new_client(provider->chat_url, HTTP_METHOD_POST) : NULL;
    if (client) {
        snprintf(header_t, 1024, "Bearer %s", pf->llm.api ? pf->llm.api : "None");
        esp_http_client_set_header(client, "Authorization", header_t);
        esp_http_client_set_header(client, "Content-Type", "application/json");

        int sent = stream_payload
            ? esp_http_send_body(client, stream_payload, chunk, CLAW_HTTP_POST_BUFFER)
            : esp_http_send_fixed(client, raw, strlen(raw));
        if (sent == 0 && esp_http_client_fetch_headers(client) >= 0) {
            esp_http_read_body(client, s, chunk, CLAW_HTTP_POST_BUFFER);
            code = esp_http_client_get_status_code(client);
        }
        esp_http_client_cleanup(client);
    }

    *response = s->data;
    if (Opt == ClawDedicated) { CLAW_FREE(chunk);CLAW_FREE(header_t); }
    else                      { MUTEX_UNLOCK(ClawMutex3); }
    return code;
}

int claw_util_Httpget(claw_profile* pf, const char* url, char** response) {
    char            Opt  = pf->ResourceOption;
    esp_http_buf_t A={0};
    esp_http_buf_t* s    = &A;
    char*           header_t = esp_http_header_buffer;
    int             code = -1;

    if(!response)return -1;
    *response=NULL;
    if(!url)return -1;

    if (Opt == ClawDedicated) {
        header_t = CLAW_CALLOC(1, 1024);
        if (!header_t) {  CLAW_FREE(header_t); return -1; }
    } else {
        if (!ClawMutex3) MUTEX_CREATE(ClawMutex3);
        MUTEX_LOCK(ClawMutex3);
    }

    esp_http_client_handle_t client = esp_http_new_client(url, HTTP_METHOD_GET);
    if (client) {
        snprintf(header_t, 1024, "Bearer %s", pf->llm.api ? pf->llm.api : "None");
        esp_http_client_set_header(client, "Authorization", header_t);

        if (esp_http_client_open(client, 0) == ESP_OK &&
            esp_http_client_fetch_headers(client) >= 0) {
            esp_http_read_body(client, s,header_t ,1024);//header buffer is reused as rx buffer
            code = esp_http_client_get_status_code(client);
        }
        esp_http_client_cleanup(client);
    }

    *response = s->data;
    if (Opt == ClawDedicated) { CLAW_FREE(header_t); }
    else                      { MUTEX_UNLOCK(ClawMutex3); }
    return code;
}

#endif
