/* App controller regression suite (GPT-sol PR#2 review):
 * - network stalls never block poll (worker-step discipline, P0-2)
 * - playback completion requires explicit EOS + drained pool (P0-4)
 * - delayed chunks / underrun / cancellation / interrupt (P0-4)
 * - failed upload never counted as uploaded (P0-5)
 * - origin-session capture/playback tags; stale rejected (P1-13)
 * - approval via worker stays idempotent (P0-5/P1 approvals)
 * - snapshot publishing (P0-3) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "flowbot/app.h"
#include "flowbot/hal.h"
static int checks=0,failures=0;
#define CHECK(c,...) do{checks++;if(!(c)){failures++;printf("FAIL %s:%d ",__FILE__,__LINE__);printf(__VA_ARGS__);printf("\n");}}while(0)
static int ws_frames=0; static char last_ws[16384];
static bool ws_fail_next=false;
static bool ws_send(void *ctx,const char *t){(void)ctx; if(ws_fail_next){ws_fail_next=false;return false;} ws_frames++;snprintf(last_ws,sizeof(last_ws),"%s",t);return true;}
static int http_calls=0;
static bool http_fail=false;
static bool http_fn(void *ctx,const char *m,const char *u,const char *b,const char *body,int *st,char *resp,size_t cap,size_t *len){
 (void)ctx;(void)m;(void)b;(void)body;http_calls++; if(http_fail){*st=0;return false;}
 const char *r="{\"decision\":\"approve\"}";
 if(strstr(u,"/voice/sessions")) r="{\"session_id\":\"voc-app-1\"}";
 else if(strstr(u,"/pair")) r="{\"device_id\":\"dev-a\",\"access_token\":\"A\",\"refresh_token\":\"R\"}";
 size_t n=strlen(r); if(n>=cap)return false; memcpy(resp,r,n+1); *st=200; if(len)*len=n; return true;}
static bool store_fn(void *ctx,const char *d,const char *a,const char *r,bool save){(void)ctx;(void)d;(void)a;(void)r;(void)save;return true;}
static fb_hal_mock_state_t mock; static fb_hal_t hal;

/* Drive the worker until the controller goes quiet (bounded). */
static void pump(fb_app_t *app, uint64_t *now){
    for(int i=0;i<200;i++){
        bool ran = fb_app_net_worker_step(app);
        fb_app_poll(app, *now += 16, 16);
        if(!ran && !app->net_busy) break;
    }
}
static void feed_reply(fb_app_t *app, fb_client_t *c, int16_t *reply, size_t n,
                       uint32_t seq, bool eos){
    fb_client_event_t ev; memset(&ev,0,sizeof(ev));
    snprintf(ev.session_id,sizeof(ev.session_id),"%s",c->backend_session);
    ev.kind=FB_CLIENT_EV_VOICE_RESPONSE_AUDIO; ev.audio.pcm=reply; ev.audio.count=n;
    ev.audio.sample_rate_hz=16000; ev.audio.channels=1; ev.audio.seq=seq;
    fb_app_on_client_event(app,&ev);
    if(eos){
        fb_client_event_t e2; memset(&e2,0,sizeof(e2));
        snprintf(e2.session_id,sizeof(e2.session_id),"%s",c->backend_session);
        e2.kind=FB_CLIENT_EV_VOICE_RESPONSE_COMPLETE;
        fb_app_on_client_event(app,&e2);
    }
}
int main(void){
  fb_hal_mock_create(&hal,&mock,320,240);
  fb_client_t c; fb_client_transport_t tr; memset(&tr,0,sizeof(tr));
  tr.http=http_fn; tr.ws_send=ws_send; tr.creds_store=store_fn;
  fb_client_init(&c,"http://127.0.0.1:9",&tr,NULL,NULL);
  static fb_app_t app; fb_app_init(&app,&c,&hal,NULL); fb_app_bind_client(&app);
  CHECK(fb_client_pair(&c,"123456","FB")==FB_CLIENT_OK,"pair");
  CHECK(app.voice.state==FB_VOICE_IDLE,"idle at boot");
  uint64_t now=1000;
  /* --- P0-2: poll never blocks on transport: create-session is enqueued,
   * not executed, by poll. Prove: after PTT+poll, no HTTP happened yet
   * and the face still updates. --- */
  fb_app_ptt_down(&app); fb_app_poll(&app,now+=16,16);
  CHECK(app.voice.state==FB_VOICE_LISTENING&&app.voice.capturing,"ptt down -> listening+capturing");
  CHECK(app.stats.net_enqueued>0,"create-session enqueued to worker (not inline)");
  CHECK(app.create_pending,"create pending until worker runs");
  pump(&app,&now);
  CHECK(!app.create_pending && c.backend_session[0],"worker created backend session");
  CHECK(strcmp(c.backend_session,"voc-app-1")==0,"backend session bound");

  int16_t chunk[320]; for(int i=0;i<320;i++)chunk[i]=(int16_t)(i*10);
  for(int k=0;k<5;k++){ chunk[0]=(int16_t)(k+1); CHECK(fb_app_capture_feed(&app,chunk,320),"capture feed posts"); pump(&app,&now); }
  CHECK(app.voice.samples_captured==1600,"1600 samples captured authoritatively");
  fb_app_ptt_up(&app); pump(&app,&now);
  CHECK(app.voice.state==FB_VOICE_THINKING,"release -> thinking");
  const fb_app_stats_t *st=fb_app_stats(&app);
  CHECK(st->uploaded_frames>0,"capture uploaded via worker (pooled frames)");
  CHECK(st->upload_failed_frames==0,"no upload failures on happy path");

  /* --- P0-4: buffered != complete. Without EOS, drained pool must NOT
   * complete the turn (starvation != end-of-stream). --- */
  {
    int16_t reply[6400]; for(int i=0;i<6400;i++)reply[i]=(int16_t)(8000*((i%4)-2));
    app.external_playback=true;
    feed_reply(&app,&c,reply,6400,1,false); /* no EOS */
    fb_app_poll(&app,now+=16,16);
    CHECK(app.voice.state==FB_VOICE_SPEAKING&&!app.voice.playing,"audio buffered: speaking state, NOT playing");
    CHECK(fb_app_face_state(&app)==FB_STATE_THINKING,"buffered audio face is THINKING (not fake speaking)");
    app.external_playback=false;
    for(int i=0;i<40;i++) fb_app_poll(&app,now+=16,16);
    CHECK(app.voice.state==FB_VOICE_SPEAKING,"starved pool without EOS does NOT complete turn");
    CHECK(st->played_turns==0,"played_turns still 0 without EOS");
    CHECK(st->playback_underruns>0,"underrun counted");
    /* now explicit EOS: drained already -> completes on next chunk path.
     * Feed a second sequenced chunk + EOS, drain it. */
    feed_reply(&app,&c,reply,3200,2,true);
    for(int i=0;i<40&&app.voice.state==FB_VOICE_SPEAKING;i++) fb_app_poll(&app,now+=16,16);
    CHECK(app.voice.state==FB_VOICE_IDLE,"EOS+drain completes turn");
    CHECK(st->played_turns==1,"played_turns==1 after EOS");
    CHECK(st->eos_received>=1,"EOS counted");
  }
  /* --- Delayed chunks with EOS first, then chunk: completion needs both --- */
  {
    fb_app_ptt_down(&app); pump(&app,&now);
    fb_app_capture_feed(&app,chunk,320); pump(&app,&now);
    fb_app_ptt_up(&app); pump(&app,&now);
    fb_client_event_t e2; memset(&e2,0,sizeof(e2));
    snprintf(e2.session_id,sizeof(e2.session_id),"%s",c.backend_session);
    e2.kind=FB_CLIENT_EV_VOICE_RESPONSE_COMPLETE;
    fb_app_on_client_event(&app,&e2); fb_app_poll(&app,now+=16,16);
    CHECK(app.pb_eos_received,"EOS latched before audio");
    int16_t reply[3200]; for(int i=0;i<3200;i++)reply[i]=4000;
    feed_reply(&app,&c,reply,3200,1,false);
    for(int i=0;i<40&&app.voice.state!=FB_VOICE_IDLE;i++) fb_app_poll(&app,now+=16,16);
    CHECK(app.voice.state==FB_VOICE_IDLE,"delayed chunk after EOS still completes");
    CHECK(st->played_turns==2,"played_turns==2");
  }
  /* --- P0-5: failed audio transmission never counted as uploaded --- */
  {
    fb_app_ptt_down(&app); pump(&app,&now);
    uint32_t up_before=st->uploaded_frames, fail_before=st->upload_failed_frames;
    fb_app_capture_feed(&app,chunk,320);
    fb_app_poll(&app,now+=16,16);
    ws_fail_next=true; /* next WS send (voice.audio upload) fails */
    pump(&app,&now);
    CHECK(st->upload_failed_frames>fail_before,"failed upload counted as failed");
    CHECK(st->uploaded_frames==up_before,"failed upload NOT counted as uploaded");
    CHECK(app.voice.state==FB_VOICE_ERROR,"turn fails visibly on upload failure");
    fb_voice_reset(&app.voice);
  }
  /* --- P1-13: stale origin-session capture rejected --- */
  {
    fb_app_ptt_down(&app); pump(&app,&now);
    uint32_t live=fb_voice_session_id(&app.voice);
    uint64_t cap_before=app.voice.samples_captured;
    uint32_t stale_before=st->stale_events_dropped;
    CHECK(fb_app_capture_feed_tagged(&app,chunk,320,live+999),"tagged feed posts (stale origin)");
    fb_app_poll(&app,now+=16,16);
    CHECK(app.voice.samples_captured==cap_before,"stale-origin chunk not fed to voice");
    CHECK(st->stale_events_dropped>stale_before,"stale capture counted");
    /* correct origin accepted */
    CHECK(fb_app_capture_feed_tagged(&app,chunk,320,live),"tagged feed posts (live origin)");
    fb_app_poll(&app,now+=16,16);
    CHECK(app.voice.samples_captured==cap_before+320,"live-origin chunk fed");
    fb_app_ptt_up(&app); pump(&app,&now);
    fb_voice_cancel(&app.voice); fb_voice_reset(&app.voice);
  }
  /* --- Stale response audio (old session) dropped --- */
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
  /* --- Snapshot publishing (P0-3): face + approval visible via snap --- */
  {
    fb_client_event_t ev; memset(&ev,0,sizeof(ev)); ev.kind=FB_CLIENT_EV_APPROVAL_REQUEST;
    snprintf(ev.id,sizeof(ev.id),"apr-app-1"); snprintf(ev.summary,sizeof(ev.summary),"Run?");
    fb_app_on_client_event(&app,&ev); fb_app_poll(&app,now+=16,16);
    CHECK(app.snap_is_approval && strcmp(app.snap_approval_id,"apr-app-1")==0,"snapshot publishes approval");
    CHECK(fb_app_face_state(&app)==FB_STATE_APPROVAL,"approval face");
    int hc_before=http_calls;
    fb_app_approve(&app); pump(&app,&now);
    CHECK(http_calls==hc_before+1&&app.pending_approval[0]=='\0',"approve sent once via worker, pending cleared");
    fb_app_on_client_event(&app,&ev); fb_app_poll(&app,now+=16,16);
    fb_app_approve(&app); pump(&app,&now);
    CHECK(http_calls==hc_before+1,"duplicate approve never re-sent");
  }
  /* --- Interrupted playback: barge-in, queued completion is stale --- */
  {
    fb_app_ptt_down(&app); pump(&app,&now);
    fb_app_capture_feed(&app,chunk,320); pump(&app,&now);
    fb_app_ptt_up(&app); pump(&app,&now);
    int16_t reply[6400]; for(int i=0;i<6400;i++)reply[i]=5000;
    app.external_playback=true;
    feed_reply(&app,&c,reply,6400,1,true);
    fb_app_poll(&app,now+=16,16);
    CHECK(app.pb_count>0&&app.voice.state==FB_VOICE_SPEAKING,"buffered for interrupt test");
    int16_t buf[3200]; const int16_t *cp=NULL; size_t cn=0; uint32_t ps=0;
    CHECK(fb_app_playback_claim(&app,&cp,&cn,&ps)&&cn>0&&ps!=0,"audio layer claims chunk + origin session");
    memcpy(buf,cp,cn*sizeof(int16_t)); (void)hal.audio.write_pcm(hal.audio.ctx,buf,cn);
    const int16_t *cp2=NULL; size_t cn2=0;
    CHECK(!fb_app_playback_claim(&app,&cp2,&cn2,&ps),"double claim refused while in-flight");
    /* completion via QUEUE (controller applies) — not direct mutation */
    fb_app_playback_done_via_queue(&app,true);
    fb_app_poll(&app,now+=16,16);
    CHECK(app.voice.playing,"playing after controller-applied first write");
    fb_app_ptt_down(&app); pump(&app,&now);
    CHECK(app.voice.state==FB_VOICE_LISTENING&&app.pb_count==0,"barge-in drains playback, listens");
    CHECK(mock.audio_interruptions>=1,"HAL interrupt invoked");
    app.external_playback=false;
    fb_voice_cancel(&app.voice); fb_voice_reset(&app.voice);
  }
  /* Factory reset wipes creds */
  fb_app_factory_reset(&app);
  CHECK(!c.paired&&app.voice.state==FB_VOICE_IDLE,"factory reset: unpaired + idle");
  printf("app: %d checks, %d failures\n",checks,failures);
  return failures?1:0;
}
