/* Bounded strict JSON field extractor (protocol v1). Replaces substring
 * search: parses objects/arrays/strings/numbers/bools/null with depth and
 * length bounds, rejects trailing garbage, duplicate keys at the same
 * object level, and malformed escapes. No allocation. Strings support
 * \\ \" \/ \n \r \t \b \f and \u00XX (Latin-1 range; other \u are
 * rejected rather than silently mangled - protocol fields are ASCII). */
#include "flowbot/json_min.h"
#include <string.h>

typedef struct { const char *p; const char *end; int depth; } js_t;

static void ws(js_t *j){ while(j->p<j->end && (*j->p==' '||*j->p=='\t'||*j->p=='\n'||*j->p=='\r')) j->p++; }

static bool parse_string_raw(js_t *j, char *out, size_t cap, size_t *olen){
    ws(j); if(j->p>=j->end||*j->p!='"') return false; j->p++; size_t n=0;
    while(j->p<j->end){
        unsigned char c=(unsigned char)*j->p++;
        if(c=='"'){ if(out&&cap){ if(n<cap) out[n]='\0'; } if(olen)*olen=n; return true; }
        if(c=='\\'){
            if(j->p>=j->end) return false;
            char e=*j->p++; char dec;
            switch(e){ case '"':dec='"';break; case '\\':dec='\\';break; case '/':dec='/';break;
                case 'n':dec='\n';break; case 'r':dec='\r';break; case 't':dec='\t';break;
                case 'b':dec='\b';break; case 'f':dec='\f';break;
                case 'u':{ if(j->end-j->p<4) return false; unsigned v=0;
                    for(int i=0;i<4;i++){ char h=j->p[i]; unsigned d;
                        if(h>='0'&&h<='9')d=h-'0'; else if(h>='a'&&h<='f')d=h-'a'+10;
                        else if(h>=0x41&&h<=0x46) d=h-0x41+10; else return false;
                    v=(v<<4)|d; }
                    j->p+=4; if(v>0x7F) return false; dec=(char)v; break; }
                default: return false; }
            if(out&&cap&&n+1<cap) out[n++]=dec; else if(out&&cap){ n++; }
            else n++;
            continue;
        }
        if(c<0x20) return false;
        if(out&&cap&&n+1<cap) out[n++]=(char)c; else n++;
    }
    return false;
}

static bool skip_value(js_t *j);

static bool skip_literal(js_t *j, const char *lit){
    size_t n=strlen(lit); if((size_t)(j->end-j->p)<n||memcmp(j->p,lit,n)!=0) return false;
    j->p+=n; return true;
}
static bool skip_number(js_t *j){
    const char *p=j->p; if(p<j->end&&*p=='-')p++;
    if(p>=j->end) return false;
    if(*p=='0')p++; else if(*p>='1'&&*p<='9'){while(p<j->end&&*p>='0'&&*p<='9')p++;}
    else return false;
    if(p<j->end&&*p=='.'){p++; if(p>=j->end||!(*p>='0'&&*p<='9'))return false;
        while(p<j->end&&*p>='0'&&*p<='9')p++;}
    if(p<j->end&&(*p=='e'||*p=='E')){p++; if(p<j->end&&(*p=='+'||*p=='-'))p++;
        if(p>=j->end||!(*p>='0'&&*p<='9'))return false;
        while(p<j->end&&*p>='0'&&*p<='9')p++;}
    j->p=p; return true;
}
static bool skip_value(js_t *j){
    ws(j); if(j->p>=j->end||j->depth>FB_JSON_MAX_DEPTH) return false;
    char c=*j->p;
    if(c=='"') return parse_string_raw(j,NULL,0,NULL);
    if(c=='{'){ j->depth++; j->p++; ws(j);
        char seen[16][96]; size_t nseen=0;
        if(j->p<j->end&&*j->p=='}'){j->p++;j->depth--;return true;}
        for(;;){ char key[96]; size_t kl=0; if(!parse_string_raw(j,key,sizeof(key),&kl))return false;
            if(kl>=sizeof(key)||nseen>=16)return false;
            for(size_t q=0;q<nseen;q++) if(strcmp(seen[q],key)==0)return false;
            memcpy(seen[nseen++],key,kl+1);
            ws(j); if(j->p>=j->end||*j->p!=':')return false; j->p++;
            if(!skip_value(j))return false;
            ws(j);
            if(j->p<j->end&&*j->p==','){j->p++;continue;}
            if(j->p<j->end&&*j->p=='}'){j->p++;j->depth--;return true;}
            return false; } }
    if(c=='['){ j->depth++; j->p++; ws(j);
        if(j->p<j->end&&*j->p==']'){j->p++;j->depth--;return true;}
        for(;;){ if(!skip_value(j))return false;
            ws(j);
            if(j->p<j->end&&*j->p==','){j->p++;continue;}
            if(j->p<j->end&&*j->p==']'){j->p++;j->depth--;return true;}
            return false; } }
    if(c=='t')return skip_literal(j,"true");
    if(c=='f')return skip_literal(j,"false");
    if(c=='n')return skip_literal(j,"null");
    return skip_number(j);
}

/* Parse one object level; if key matches, capture string/number/bool
 * value into out (for numbers/bools the literal text). seen[] guards
 * duplicate keys at this level. Returns FOUND or FOUND_NUMBER, 0 absent,
 * -1 malformed. */
enum { FOUND = 1, FOUND_NUMBER = 2 };
static int scan_object(js_t *j, const char *want, char *out, size_t cap){
    ws(j); if(j->p>=j->end||*j->p!='{') return -1;
    j->depth++; j->p++; ws(j);
    int result=0; char seen[16][96]; size_t nseen=0;
    if(j->p<j->end&&*j->p=='}'){j->p++;j->depth--;return 0;}
    for(;;){
        char key[96]; size_t kl=0;
        if(!parse_string_raw(j,key,sizeof(key),&kl)||kl>=sizeof(key)){ j->depth--; return -1; }
        if(nseen>=16){ j->depth--; return -1; }
        for(size_t q=0;q<nseen;q++) if(strcmp(seen[q],key)==0){ j->depth--; return -1; }
        memcpy(seen[nseen++],key,kl+1);
        ws(j); if(j->p>=j->end||*j->p!=':'){j->depth--;return -1;} j->p++; ws(j);
        if(strcmp(key,want)==0){
            if(j->p<j->end&&*j->p=='"'){
                /* Write straight into the caller's buffer (which may be
                 * far larger than FB_JSON_TEXT_MAX, e.g. audio_b64) and
                 * reject if the value does not fit: no silent truncation. */
                size_t vl=0;
                char *dst=(out&&cap)?out:NULL;
                if(!parse_string_raw(j,dst,cap,&vl)){j->depth--;return -1;}
                if(dst){
                    if(vl+1>cap){j->depth--;return -1;}
                    out[vl]='\0';
                }
                result=1;
            } else if(j->p<j->end&&(*j->p=='t'||*j->p=='f')){
                const char *s=j->p; if(!skip_value(j)){j->depth--;return -1;}
                if(out&&cap){ size_t c=(size_t)(j->p-s); if(c>=cap){j->depth--;return -1;} memcpy(out,s,c); out[c]='\0'; }
                result=1;
            } else if(j->p<j->end&&(*j->p=='-'||(*j->p>='0'&&*j->p<='9'))){
                const char *s=j->p; if(!skip_value(j)){j->depth--;return -1;}
                if(out&&cap){ size_t c=(size_t)(j->p-s); if(c>=cap){j->depth--;return -1;} memcpy(out,s,c); out[c]='\0'; }
                result=FOUND_NUMBER;
            } else if(!skip_value(j)){ j->depth--; return -1; }
        } else if(!skip_value(j)){ j->depth--; return -1; }
        ws(j);
        if(j->p<j->end&&*j->p==','){j->p++;continue;}
        if(j->p<j->end&&*j->p=='}'){j->p++;j->depth--;return result;}
        j->depth--; return -1;
    }
}

bool fb_json_validate(const char *json){
    if(!json) return false;
    js_t j={json,json+strlen(json),0};
    if(!skip_value(&j)) return false;
    ws(&j); return j.p==j.end;
}

/* path: dot-separated keys, depth <= FB_JSON_MAX_DEPTH; final component
 * is the string/number/bool field. Returns 0 on absent/mistyped/
 * malformed/truncated, or else what it found. */
static int find(const char *json, const char *path, char *out, size_t cap){
    if(!json||!path||!out||cap==0) return 0;
    /* Split path into components. */
    char keys[FB_JSON_MAX_DEPTH][96]; int nk=0;
    const char *p=path;
    while(*p){
        const char *dot=strchr(p,'.'); size_t len=dot?(size_t)(dot-p):strlen(p);
        if(len==0||len>=sizeof(keys[0])||nk>=FB_JSON_MAX_DEPTH) return false;
        memcpy(keys[nk],p,len); keys[nk][len]='\0'; nk++;
        if(!dot) break;
        p=dot+1;
    }
    if(nk==0) return false;
    js_t j={json,json+strlen(json),0};
    /* Validate whole document first (strict: trailing garbage fails). */
    { js_t v=j; if(!skip_value(&v)) return false; ws(&v); if(v.p!=v.end) return false; }
    for(int i=0;i<nk-1;i++){
        /* Descend: find object value for keys[i], reparse its span. */
        js_t cur=j; char dummy[1];
        /* Locate the value span by scanning this object level manually:
         * reuse scan_object with scratch for scalars; for objects we
         * need the raw span, so walk tokens here. */
        ws(&cur); if(cur.p>=cur.end||*cur.p!='{') return false;
        cur.depth++; cur.p++; ws(&cur);
        bool found=false;
        if(cur.p<cur.end&&*cur.p=='}'){ cur.p++; }
        else{
            for(;;){
                char key[96]; size_t kl=0;
                if(!parse_string_raw(&cur,key,sizeof(key),&kl)) return false;
                ws(&cur); if(cur.p>=cur.end||*cur.p!=':') return false; cur.p++; ws(&cur);
                if(strcmp(key,keys[i])==0){
                    if(cur.p>=cur.end||*cur.p!='{') return false;
                    found=true; break;
                }
                if(!skip_value(&cur)) return false;
                ws(&cur);
                if(cur.p<cur.end&&*cur.p==','){cur.p++;continue;}
                break;
            }
        }
        (void)dummy;
        if(!found) return false;
        j=cur; /* points at nested object */
    }
    js_t fin=j;
    int r=scan_object(&fin, keys[nk-1], out, cap);
    if(r<=0) return 0;
    /* No end-pointer check here: for nested paths `fin` stops at the
     * inner object's close (outer closes remain). Whole-document
     * well-formedness was already enforced above. */
    return r; /* scan_object already enforced fit-or-fail */
}

bool fb_json_get(const char *json, const char *path, char *out, size_t cap){
    return find(json,path,out,cap)>0;
}

bool fb_json_get_count(const char *json, const char *path, uint32_t *out){
    char digits[10]; uint32_t n=0;
    if(find(json,path,digits,sizeof(digits))!=FOUND_NUMBER) return false;
    for(const char *d=digits;*d;d++){ if(*d<'0'||*d>'9') return false; n=n*10+(uint32_t)(*d-'0'); }
    *out=n; return true;
}
