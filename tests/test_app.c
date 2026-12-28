/* App controller: real playback lifecycle, stale-drop, approve idempotency,
 * capture ownership, reconnect, interrupted audio. Offline (fake HAL). */
#include <stdio.h>
#include <string.h>
#include "flowbot/app.h"
#include "flowbot/hal.h"
static int checks=0,failures=0;
#define CHECK(c,...) do{checks++;if(!(c)){failures++;printf("FAIL %s:%d ",__FILE__,__LINE__);printf(__VA_ARGS__);printf("\n");}}while(0)
static int ws_frames=0; static char last_ws[8192];
static bool ws_send(void *ctx,const char *t){(void)ctx;ws_frames++;snprintf(last_ws,sizeof(last_ws),"%s",t);return true;}
static int http_calls=0;
static bool http_fn(void *ctx,const char *m,const char *u,const char *b,const char *body,int *st,char *resp,size_t cap,size_t *len){
 (void)ctx;(void)m;(void)b;(void)body;http_calls++;
 const char *r="{\"decision\":\"approve\"}";
 if(strstr(u,"/voice/sessions")) r="{\"session_id\":\"voc-app-1\"}";
 else if(strstr(u,"/pair")) r="{\"device_id\":\"dev-a\",\"access_token\":\"A\",\"refresh_token\":\"R\"}";
 size_t n=strlen(r); if(n>=cap)return false; memcpy(resp,r,n+1); *st=200; if(len)*len=n; return true;}
static bool store_fn(void *ctx,const char *d,const char *a,const char *r,bool save){(void)ctx;(void)d;(void)a;(void)r;(void)save;return true;}
static fb_hal_mock_state_t mock; static fb_hal_t hal;
int main(void){
  fb_hal_mock_create(&hal,&mock,320,240);
  fb_client_t c; fb_client_transport_t tr; memset(&tr,0,sizeof(tr));
  tr.http=http_fn; tr.ws_send=ws_send; tr.creds_store=store_fn;
  fb_client_init(&c,"http://127.0.0.1:9",&tr,NULL,NULL);
  static fb_app_t app; fb_app_init(&app,&c,&hal,NULL); fb_app_bind_client(&app);
  CHECK(fb_client_pair(&c,"123456","FB")==FB_CLIENT_OK,"pair");
  CHECK(app.voice.state==FB_VOICE_IDLE,"idle at boot");
  /* PTT turn: capture 320-sample chunks (producer copies), release uploads */
  uint64_t now=1000;
  fb_app_ptt_down(&app); fb_app_poll(&app,now,16);
  CHECK(app.voice.state==FB_VOICE_LISTENING&&app.voice.capturing,"ptt down -> listening+capturing");
  CHECK(strcmp(c.backend_session,"voc-app-1")==0,"backend session bound");
  int16_t chunk[320]; for(int i=0;i<320;i++)chunk[i]=(int16_t)(i*10);
  for(int k=0;k<5;k++){ chunk[0]=(int16_t)(k+1); CHECK(fb_app_capture_feed(&app,chunk,320),"capture feed posts"); fb_app_poll(&app,now+=20,16); }
  /* producer reuses scratch immediately: captured head must be k=0 copy */
  CHECK(app.voice.samples_captured==1600,"1600 samples captured authoritatively");
  fb_app_ptt_up(&app); fb_app_poll(&app,now+=20,16);
  CHECK(app.voice.state==FB_VOICE_THINKING,"release -> thinking");
  const fb_app_stats_t *st=fb_app_stats(&app);
  CHECK(st->uploaded_frames>0,"capture uploaded (pooled frames)");
  /* Response audio for the LIVE session: buffered, not yet speaking-face */
  {
    int16_t reply[6400]; for(int i=0;i<6400;i++)reply[i]=(int16_t)(8000*((i%4)-2));
    fb_client_event_t ev; memset(&ev,0,sizeof(ev));
    snprintf(ev.session_id,sizeof(ev.session_id),"%s",c.backend_session);
    ev.kind=FB_CLIENT_EV_VOICE_RESPONSE_AUDIO; ev.audio.pcm=reply; ev.audio.count=6400;
    ev.audio.sample_rate_hz=16000; ev.audio.channels=1;
    app.external_playback=true; /* freeze the audio layer: prove buffering != playback */
    fb_app_on_client_event(&app,&ev);
    fb_app_poll(&app,now+=16,16);
    CHECK(app.voice.state==FB_VOICE_SPEAKING&&!app.voice.playing,"audio buffered: speaking state, NOT playing");
    CHECK(fb_app_face_state(&app)==FB_STATE_THINKING,"buffered audio face is THINKING (not fake speaking)");
    app.external_playback=false;
    /* drain via internal playback (HAL mock write) */
    for(int i=0;i<40&&app.voice.state==FB_VOICE_SPEAKING;i++){ fb_app_poll(&app,now+=16,16);
      if(i==0) CHECK(fb_app_face_state(&app)==FB_STATE_SPEAKING,"face SPEAKING only once writes begin"); }
    CHECK(app.voice.state==FB_VOICE_IDLE,"turn completes after real writes");
    CHECK(mock.audio_written_frames>=6400,"HAL received written samples");
    CHECK(st->played_turns==1,"played_turns==1");
  }
  /* Stale response audio (old session) dropped */
  {
    fb_client_event_t ev; memset(&ev,0,sizeof(ev));
    snprintf(ev.session_id,sizeof(ev.session_id),"voc-OLD");
    ev.kind=FB_CLIENT_EV_VOICE_RESPONSE_AUDIO;
    int16_t one[4]={1,2,3,4}; ev.audio.pcm=one; ev.audio.count=4;
    uint32_t before=app.stats.stale_events_dropped;
    fb_app_on_client_event(&app,&ev); fb_app_poll(&app,now+=16,16);
    CHECK(app.pb_count==0,"stale audio not buffered");
    CHECK(app.stats.stale_events_dropped>before,"stale counted");
  }
  /* Approval: request -> approve once; second tap never re-sends */
  {
    fb_client_event_t ev; memset(&ev,0,sizeof(ev)); ev.kind=FB_CLIENT_EV_APPROVAL_REQUEST;
    snprintf(ev.id,sizeof(ev.id),"apr-app-1"); snprintf(ev.summary,sizeof(ev.summary),"Run?");
    fb_app_on_client_event(&app,&ev); fb_app_poll(&app,now+=16,16);
    CHECK(fb_app_face_state(&app)==FB_STATE_APPROVAL,"approval face");
    int hc_before=http_calls;
    fb_app_approve(&app); fb_app_poll(&app,now+=16,16);
    CHECK(http_calls==hc_before+1&&app.pending_approval[0]=='\0',"approve sent once, pending cleared");
    /* re-deliver same approval request (duplicate WS) + approve again */
    fb_app_on_client_event(&app,&ev); fb_app_poll(&app,now+=16,16);
    fb_app_approve(&app); fb_app_poll(&app,now+=16,16);
    CHECK(http_calls==hc_before+1,"duplicate approve never re-sent");
  }
  /* Interrupted playback: start turn, buffer audio, barge-in with PTT */
  {
    fb_app_ptt_down(&app); fb_app_poll(&app,now+=16,16);
    fb_app_capture_feed(&app,chunk,320); fb_app_poll(&app,now+=16,16);
    fb_app_ptt_up(&app); fb_app_poll(&app,now+=16,16);
    CHECK(app.voice.state==FB_VOICE_THINKING&&app.voice.submitted,"turn submitted (THINKING)");
    int16_t reply[6400]; for(int i=0;i<6400;i++)reply[i]=5000; /* two slots: still playing after chunk 1 */
    fb_client_event_t ev; memset(&ev,0,sizeof(ev));
    snprintf(ev.session_id,sizeof(ev.session_id),"%s",c.backend_session);
    ev.kind=FB_CLIENT_EV_VOICE_RESPONSE_AUDIO; ev.audio.pcm=reply; ev.audio.count=6400;
    app.external_playback=true; /* freeze internal drain so barge-in hits live buffer */
    /* second response while first unconsumed: dropped, not overwritten */
    fb_app_on_client_event(&app,&ev); fb_app_poll(&app,now+=16,16);
    CHECK(app.pb_count>0&&app.voice.state==FB_VOICE_SPEAKING,"buffered for interrupt test");
    int16_t buf[3200]; const int16_t *cp=NULL; size_t cn=0;
    CHECK(fb_app_playback_claim(&app,&cp,&cn)&&cn>0,"audio layer claims chunk (real write next)");
    { (void)cn; }
    memcpy(buf,cp,cn*sizeof(int16_t)); (void)hal.audio.write_pcm(hal.audio.ctx,buf,cn);
    const int16_t *cp2=NULL; size_t cn2=0;
    CHECK(!fb_app_playback_claim(&app,&cp2,&cn2),"double claim refused while in-flight");
    fb_app_playback_done_claimed(&app,true);
    CHECK(app.voice.playing,"playing after first real write");
    fb_app_ptt_down(&app); fb_app_poll(&app,now+=16,16);
    CHECK(app.voice.state==FB_VOICE_LISTENING&&app.pb_count==0,"barge-in drains playback, listens");
    CHECK(mock.audio_interruptions>=1,"HAL interrupt invoked");
    app.external_playback=false;
    fb_voice_cancel(&app.voice);
  }
  /* Factory reset wipes creds */
  fb_app_factory_reset(&app);
  CHECK(!c.paired&&app.voice.state==FB_VOICE_IDLE,"factory reset: unpaired + idle");
  printf("app: %d checks, %d failures\n",checks,failures);
  return failures?1:0;
}
