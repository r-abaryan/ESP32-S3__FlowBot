/* WS reassembly: transport chunking (payload_offset/payload_len) AND
 * protocol continuation frames (opcode 0x0 + fin) must both validate. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "flowbot/ws_reasm.h"
static int fails, checks;
#define CHECK(c,m) do{checks++; if(!(c)){fails++; printf("FAIL %s\n",m);} else printf("ok %s\n",m);}while(0)
static char got[8192]; static int got_op, got_calls;
static void sink(void *ctx,int op,const char*d,size_t n){(void)ctx;got_op=op;got_calls++;memcpy(got,d,n<sizeof(got)-1?n:sizeof(got)-1);got[n<sizeof(got)-1?n:sizeof(got)-1]='\0';}
static void feed_str(fb_ws_reasm_t*r,int op,const char*s,size_t off,size_t plen,int fin){fb_ws_reasm_feed(r,op,(const uint8_t*)s,strlen(s),off,plen,fin,sink,NULL);}
int main(void){
 fb_ws_reasm_t r; static char storage[FB_WS_REASM_MAX]; CHECK(fb_ws_reasm_init(&r, storage, sizeof(storage)),"init binds storage");
 const char *msg="{\"hello\":\"world\"}"; size_t L=strlen(msg);
 /* 1. single chunk, offset/len known */
 got_calls=0; feed_str(&r,1,msg,0,L,1); CHECK(got_calls==1&&strcmp(got,msg)==0,"single known-offset chunk");
 /* 2. transport chunking: same logical frame split by offset */
 fb_ws_reasm_reset(&r); got_calls=0;
 feed_str(&r,1,"{\"hel",0,L,1); feed_str(&r,1,"lo\":\"world\"}",5,L,1);
 /* second opening frame while in-progress = interleave? No: transport chunks of one event stream arrive as DATA events with opcode of frame; our feeder treats a second 0x1 mid-message as interleaved -> must use continuation semantics below. This documents that shape is rejected. */
 CHECK(got_calls==0&&r.rx_incomplete>=1,"second opening frame mid-message rejected");
 /* 3. protocol fragmentation: text fin=0 + continuation fin=1, offsets known */
 fb_ws_reasm_reset(&r); got_calls=0;
 feed_str(&r,1,"{\"hel",0,L,0); feed_str(&r,0,"lo\":\"world\"}",5,L,1);
 CHECK(got_calls==1&&strcmp(got,msg)==0,"protocol continuation reassembled");
 /* 4. gap in offsets rejected */
 fb_ws_reasm_reset(&r); got_calls=0; uint32_t before=r.rx_incomplete;
 feed_str(&r,1,"{\"hel",0,L,0); feed_str(&r,0,"world\"}",9,L,1);
 CHECK(got_calls==0&&r.rx_incomplete>before,"offset gap rejected");
 /* 5. payload_len disagreement rejected */
 fb_ws_reasm_reset(&r); got_calls=0;
 feed_str(&r,1,"{\"hel",0,L,0); feed_str(&r,0,"lo\":\"world\"}",5,L+3,1);
 CHECK(got_calls==0,"payload_len change rejected");
 /* 6. truncated final (fin but len<payload_len) rejected */
 fb_ws_reasm_reset(&r); got_calls=0;
 feed_str(&r,1,"{\"hel",0,L,1);
 CHECK(got_calls==0,"truncated fin rejected");
 /* 7. unknown offsets: sequential append still works (host seam) */
 fb_ws_reasm_reset(&r); got_calls=0;
 fb_ws_reasm_feed(&r,1,(const uint8_t*)"{\"a\"",4,SIZE_MAX,SIZE_MAX,0,sink,NULL);
 fb_ws_reasm_feed(&r,0,(const uint8_t*)":1}",3,SIZE_MAX,SIZE_MAX,1,sink,NULL);
 CHECK(got_calls==1&&strcmp(got,"{\"a\":1}")==0,"unknown-offset sequential append");
 /* 8. oversized payload_len rejected + counted */
 fb_ws_reasm_reset(&r); got_calls=0; uint32_t ov=r.rx_overflow;
 feed_str(&r,1,"x",0,FB_WS_REASM_MAX+1,1);
 CHECK(got_calls==0&&r.rx_overflow>ov,"oversized payload_len dropped");
 /* 9. orphan continuation rejected */
 fb_ws_reasm_reset(&r); got_calls=0; before=r.rx_incomplete;
 feed_str(&r,0,"x",0,1,1);
 CHECK(got_calls==0&&r.rx_incomplete>before,"orphan continuation rejected");
 /* 10. binary opcode preserved, not delivered as text sink mismatch */
 fb_ws_reasm_reset(&r); got_calls=0;
 feed_str(&r,2,"bin",0,3,1);
 CHECK(got_calls==1&&got_op==2,"binary opcode preserved");
 /* 11. interleaved new message drops previous */
 fb_ws_reasm_reset(&r); got_calls=0;
 feed_str(&r,1,"{\"part",0,L,0); feed_str(&r,1,msg,0,L,1);
 CHECK(got_calls==1&&strcmp(got,msg)==0,"interleave drops previous, new completes");
 /* 12. chunk exceeding declared payload_len rejected */
 fb_ws_reasm_reset(&r); got_calls=0;
 feed_str(&r,1,msg,0,5,1);
 CHECK(got_calls==0,"chunk beyond payload_len rejected");
 /* 13. pieces whose sizes, places and kinds are made up. Each piece is a copy of
  * its exact size, so the sanitizers see a read past its end. */
 fb_ws_reasm_reset(&r); got_calls=0;
 uint32_t seed=1; size_t longest=0;
 for(int i=0;i<200000;i++){
  static const size_t made_up[]={0,1,5,FB_WS_REASM_MAX-1,FB_WS_REASM_MAX,FB_WS_REASM_MAX+1,SIZE_MAX-1,SIZE_MAX};
  uint32_t dice[4]; for(int d=0;d<4;d++){seed=seed*1664525u+1013904223u; dice[d]=seed>>8;}
  size_t length=dice[0]%8==0?dice[0]%(2*FB_WS_REASM_MAX):dice[0]%16;
  size_t offset=dice[1]%2?r.len:made_up[dice[1]/2%8], total=dice[2]%2?r.len+length:made_up[dice[2]/2%8];
  uint8_t*piece=malloc(length+!length); memset(piece,'a',length);
  int before=got_calls;
  fb_ws_reasm_feed(&r,(int)(dice[3]%4),piece,length,offset,total,(int)(dice[3]/4%2),sink,NULL);
  if(got_calls!=before&&strlen(got)>longest) longest=strlen(got);
  free(piece);
 }
 CHECK(got_calls>0&&longest<=FB_WS_REASM_MAX,"made-up pieces never leave the buffer");
 printf("ws_reasm: %d checks, %d failures\n",checks,fails);
 return fails?1:0;
}
