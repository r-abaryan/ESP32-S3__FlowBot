/* Form decoding (P1-15 regression): passwords with spaces, ampersands,
 * percent signs, plus signs and other specials must round-trip exactly;
 * malformed escapes and overflow must be rejected, never truncated. */
#include <stdio.h>
#include <string.h>
#include "flowbot/form_decode.h"
static int checks=0,failures=0;
#define CHECK(c,...) do{checks++;if(!(c)){failures++;printf("FAIL %s:%d ",__FILE__,__LINE__);printf(__VA_ARGS__);printf("\n");}}while(0)
static bool enc_field(const char *body, const char *key, char *out, size_t cap) {
    return fb_form_field(body, strlen(body), key, out, cap);
}
int main(void){
    char out[128];
    /* special-character password: a b&c%d+e=f (encoded) */
    const char *b1 = "ssid=Home&password=a+b%26c%25d%2Be%3Df&code=246810";
    CHECK(enc_field(b1,"ssid",out,sizeof(out)) && strcmp(out,"Home")==0,"ssid plain");
    CHECK(enc_field(b1,"password",out,sizeof(out)) && strcmp(out,"a b&c%d+e=f")==0,
          "password specials round-trip: got '%s'", out);
    CHECK(enc_field(b1,"code",out,sizeof(out)) && strcmp(out,"246810")==0,"code field");
    /* exact-match: 'password' must not match 'xpassword' or 'pass' */
    const char *b2 = "xpassword=wrong&password=right&pass=short";
    CHECK(enc_field(b2,"password",out,sizeof(out)) && strcmp(out,"right")==0,"exact key, no substring");
    /* leading + and %20 both decode to space */
    const char *b3 = "password=%20lead+%2Btrail%20";
    CHECK(enc_field(b3,"password",out,sizeof(out)) && strcmp(out," lead +trail ")==0,"space variants");
    /* malformed escapes rejected */
    CHECK(!enc_field("password=%2Gxx","password",out,sizeof(out)),"bad hex rejected");
    CHECK(!enc_field("password=%4","password",out,sizeof(out)),"truncated escape rejected");
    CHECK(!enc_field("password=abc%","password",out,sizeof(out)),"dangling pct rejected");
    /* overflow rejected (never truncated secret) */
    char small[4];
    CHECK(!fb_form_field("password=longpassword", 20, "password", small, sizeof(small)),"overflow rejected");
    /* absent field */
    CHECK(!enc_field("ssid=X","password",out,sizeof(out)) && out[0]=='\0',"absent field false+empty");
    /* empty value is present-but-empty */
    CHECK(enc_field("password=&ssid=Y","password",out,sizeof(out)) && out[0]=='\0',"empty value");
    /* value containing '=' encoded as %3D stays in value, raw '=' after
     * the first separator is part of the value per form semantics */
    CHECK(enc_field("password=a=b","password",out,sizeof(out)) && strcmp(out,"a=b")==0,"raw = inside value");
    printf("form_decode: %d checks, %d failures\n",checks,failures);
    return failures?1:0;
}
