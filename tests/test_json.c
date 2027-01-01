/* The JSON reader takes whole, well-formed documents only. */
#include <string.h>

#include "check.h"
#include "flowbot/json_min.h"

int main(void) {
    char out[256];
    CHECK(fb_json_get("{\"a\":{\"b\":\"hi\"}}", "a.b", out, sizeof(out)) && strcmp(out, "hi") == 0, "nested path");
    CHECK(fb_json_get("{\"n\":-12.5e2}", "n", out, sizeof(out)) && strcmp(out, "-12.5e2") == 0, "number");
    CHECK(fb_json_get("{\"n\":\"Caf\xc3\xa9\"}", "n", out, sizeof(out)) && strcmp(out, "Caf\xc3\xa9") == 0, "UTF-8");
    CHECK(fb_json_validate("{\"x\":[true,null,{\"y\":\"z\"}]}"), "deep document");
    CHECK(!fb_json_get("{\"a\":1,\"a\":2}", "a", out, sizeof(out)), "duplicate key");
    CHECK(!fb_json_get("{\"a\":\"unterminated}", "a", out, sizeof(out)), "unterminated");
    CHECK(!fb_json_get("{\"a\":\"toolongvalue\"}", "a", out, 4), "never cut");
    CHECK(!fb_json_get("{\"a\":123456}", "a", out, 4) && !fb_json_get("{\"a\":true}", "a", out, 4), "nor is a number, or true");
    CHECK(!fb_json_get("{\"a\":{\"b\":1}}", "a.b.c", out, sizeof(out)), "path through a number");
    CHECK(!fb_json_validate("{\"a\":1} trailing"), "trailing text");
    CHECK(!fb_json_validate("{\"a\":}"), "malformed");
    return finish("json");
}
