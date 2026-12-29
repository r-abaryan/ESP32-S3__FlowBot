/* Strict JSON + client session/approval/persist/reconnect units. */
#include <stdio.h>
#include <string.h>
#include "flowbot/device_client.h"
#include "flowbot/json_min.h"
static int checks=0,failures=0;
#define CHECK(c,m) do{checks++;if(!(c)){failures++;printf("FAIL %s:%d %s\n",__FILE__,__LINE__,m);}}while(0)
static fb_client_event_t last; static int n_ev;
static bool fail_store=false;
static bool store_fn(void *ctx,const char *d,const char *a,const char *r,bool save){(void)ctx;(void)d;(void)a;(void)r;(void)save;return !fail_store;}
static bool cap_ws(void *ctx,const char *t){(void)ctx;(void)t;return true;}
static int http_calls=0;
static bool cap_http(void *ctx,const char *m,const char *u,const char *b,const char *body,int *st,char *resp,size_t cap,size_t *len){
  (void)ctx;(void)m;(void)u;(void)b;(void)body; http_calls++; *st=200;
  const char *r = strstr(u,"/pair") ? "{\"device_id\":\"dev-9\",\"access_token\":\"A\",\"refresh_token\":\"R\"}" : "{\"decision\":\"approve\"}";
  /* approval POST must be recorded only when called: url checked by caller via count */
  size_t n=strlen(r); if(n>=cap)return false; memcpy(resp,r,n+1); if(len)*len=n; return true;}
static void on_ev(void *ctx,const fb_client_event_t *ev){(void)ctx;last=*ev;n_ev++;}
int main(void){
  char out[256];
  CHECK(fb_json_get("{\"a\":{\"b\":\"hi\"}}","a.b",out,sizeof(out))&&strcmp(out,"hi")==0,"nested path");
  CHECK(!fb_json_get("{\"a\":1,\"a\":2}","a",out,sizeof(out)),"duplicate key rejected");
  CHECK(!fb_json_validate("{\"a\":1} trailing"),"trailing garbage rejected");
  CHECK(!fb_json_validate("{\"a\":}"),"malformed rejected");
  CHECK(!fb_json_get("{\"a\":\"unterminated}","a",out,sizeof(out)),"unterminated rejected");
  CHECK(fb_json_get("{\"n\":-12.5e2}","n",out,sizeof(out))&&strcmp(out,"-12.5e2")==0,"number literal");
  CHECK(!fb_json_get("{\"a\":\"toolongvalue\"}","a",out,4),"strict no-truncation");
  CHECK(fb_json_validate("{\"x\":[true,null,{\"y\":\"z\"}]}"),"deep doc validates");
  CHECK(!fb_json_get("{\"a\":{\"b\":1}}","a.b.c",out,sizeof(out)),"path through scalar rejected");
  /* b64 strict round-trip + rejects */
  uint8_t raw[300]; char enc[512]; uint8_t dec[300]; size_t dl=0;
  for(int i=0;i<300;i++)raw[i]=(uint8_t)(i*37);
  CHECK(fb_b64_encode(raw,300,enc,sizeof(enc))&&fb_b64_decode(enc,dec,sizeof(dec),&dl)&&dl==300&&memcmp(raw,dec,300)==0,"b64 round-trip 300B");
  CHECK(!fb_b64_decode("AB!=",dec,sizeof(dec),&dl),"b64 bad alphabet rejected");
  CHECK(!fb_b64_decode("ABC",dec,sizeof(dec),&dl),"b64 bad length rejected");
  CHECK(!fb_b64_decode("QQ==QQ==",dec,sizeof(dec),&dl),"b64 mid padding rejected");
  /* client: session validation + version + stale counting */
  fb_client_t c; fb_client_transport_t tr; memset(&tr,0,sizeof(tr));
  tr.ws_send=cap_ws; tr.creds_store=store_fn; tr.http=cap_http;
  fb_client_init(&c,"http://127.0.0.1:9",&tr,on_ev,NULL);
  CHECK(fb_client_restore_credentials(&c,"dev-1","acc","ref"),"restore");
  (void)0;
  /* bind backend session voc-live via create path shortcut: set directly (struct is public) */
  snprintf(c.backend_session,sizeof(c.backend_session),"voc-live");
  c.enforce_sessions=true; /* strict-session mode (app binds this in production) */
  n_ev=0;
  CHECK(fb_client_handle_ws_message(&c,"{\"v\":1,\"type\":\"agent.state\",\"state\":\"idle\",\"session_id\":\"voc-old\"}")==FB_CLIENT_OK&&last.kind==FB_CLIENT_EV_ERROR&&strcmp(last.code,"stale_session")==0,"stale agent.state dropped+counted");
  CHECK(c.stale_events_dropped==1,"stale counter");
  CHECK(fb_client_handle_ws_message(&c,"{\"v\":2,\"type\":\"agent.state\",\"state\":\"idle\"}")==FB_CLIENT_ERR_PARSE,"v2 rejected");
  CHECK(fb_client_handle_ws_message(&c,"{\"v\":1,\"type\":\"agent.state\",\"state\":\"idle\",\"session_id\":\"voc-live\"}")==FB_CLIENT_OK&&last.kind==FB_CLIENT_EV_AGENT_STATE,"live session accepted");
  CHECK(fb_client_handle_ws_message(&c,"{\"v\":1,\"type\":\"voice.transcript\",\"text\":\"x\"}")==FB_CLIENT_OK&&strcmp(last.code,"stale_session")==0,"missing sid on bound session dropped");
  /* response audio: valid frame decodes */
  {
    int16_t pcm[8]={0,1000,-1000,32767,-32768,12345,-2222,7}; char b[64];
    CHECK(fb_b64_encode((uint8_t*)pcm,sizeof(pcm),b,sizeof(b)),"encode reply");
    char msg[512];
    snprintf(msg,sizeof(msg),"{\"v\":1,\"type\":\"voice.response_audio\",\"session_id\":\"voc-live\",\"format\":\"pcm_s16le\",\"sample_rate_hz\":16000,\"channels\":1,\"audio_b64\":\"%s\"}",b);
    CHECK(fb_client_handle_ws_message(&c,msg)==FB_CLIENT_OK&&last.kind==FB_CLIENT_EV_VOICE_RESPONSE_AUDIO&&last.audio.count==8&&last.audio.pcm[3]==32767,"response audio decoded");
    snprintf(msg,sizeof(msg),"{\"v\":1,\"type\":\"voice.response_audio\",\"session_id\":\"voc-live\",\"format\":\"mp3\",\"audio_b64\":\"%s\"}",b);
    CHECK(fb_client_handle_ws_message(&c,msg)==FB_CLIENT_ERR_PARSE&&strcmp(last.code,"bad_audio_format")==0,"bad format rejected");
  }
  /* approvals: invalid decision, idempotent duplicate (HTTP called once) */
  http_calls=0;
  CHECK(fb_client_decide_approval_http(&c,"apr-9","maybe")==FB_CLIENT_ERR_INVALID&&http_calls==0,"bad decision rejected pre-send");
  CHECK(fb_client_decide_approval_http(&c,"apr-9","approve")==FB_CLIENT_OK&&http_calls==1,"first approve sent");
  CHECK(fb_client_decide_approval_http(&c,"apr-9","deny")==FB_CLIENT_OK&&http_calls==1,"duplicate never re-sent (any decision)");
  CHECK(fb_client_approval_already_decided(&c,"apr-9"),"already_decided predicate");
  /* persist failure counted */
  uint32_t before=c.persist_failures; fail_store=true;
  (void)fb_client_pair(&c,"123456","FB");
  CHECK(c.persist_failures==before+1,"persist failure counted");
  fail_store=false;
  /* backoff: device-seeded, bounded, reset */
  fb_client_set_backoff_seed(&c,4242);
  uint32_t d0=fb_client_backoff_delay_ms(&c);
  fb_client_backoff_advance(&c); uint32_t d1=fb_client_backoff_delay_ms(&c);
  CHECK(d1>=d0&&d0>=500&&d1<=30000,"backoff grows bounded seeded");
  for(int i=0;i<50;i++)fb_client_backoff_advance(&c);
  CHECK(fb_client_backoff_delay_ms(&c)<=30000,"backoff capped 30s");
  fb_client_backoff_reset(&c);
  CHECK(fb_client_backoff_delay_ms(&c)==d0,"backoff reset deterministic");
  printf("json_client: %d checks, %d failures\n",checks,failures);
  return failures?1:0;
}
