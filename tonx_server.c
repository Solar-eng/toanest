/* Toanest sunucu - arayuz ile tonx.exe arasinda kucuk bir kopru.
 *
 * Derle: gcc -O2 -o tonx_server.exe tonx_server.c -lws2_32
 * Calistir: BASLAT.bat  (veya dogrudan tonx_server.exe)
 * Sonra tarayicida: http://127.0.0.1:8765
 *
 * Uc noktalar:
 *   GET  /                  -> ui/index.html
 *   GET  /api/ping          -> {"ok":true,"version":"0.3","tools":{...}}
 *   POST /api/analyze       -> multipart/form-data (file | url, name, device, ir, stem)
 *                              tonx.exe'yi calistirir, JSON raporu dondurur
 *   GET  /api/download?kind=h|r|w|j[&inline=1] -> son uretilen dosya
 *   GET  /api/preview?kind=w -> gitar izinden 30 saniyelik dinleme ornegi
 *
 * Medya araclari (tools/ klasoru):
 *   ffmpeg.exe   -> MP3/M4A/OGG/FLAC/... -> WAV
 *   yt-dlp.exe   -> YouTube (ve destekledigi siteler) baglantisi -> WAV
 *
 * Not: yalnizca 127.0.0.1'e baglanir; disariya acilmaz.
 */
#define _WIN32_WINNT 0x0601
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#define PORT 8765
#define MAXBODY (400u*1024u*1024u)   /* 400 MB */

typedef struct { char *p; size_t n, cap; } Buf;
static void buf_add(Buf *b, const void *d, size_t n){
    if(b->n + n + 1 > b->cap){
        size_t nc = b->cap ? b->cap : 8192;
        while(nc < b->n + n + 1) nc *= 2;
        b->p = realloc(b->p, nc); b->cap = nc;
    }
    memcpy(b->p + b->n, d, n); b->n += n; b->p[b->n] = 0;
}
static void buf_str(Buf *b, const char *s){ buf_add(b, s, strlen(s)); }

/* ------------------------------------------------------------------ */
static void send_all(SOCKET s, const void *d, size_t n){
    const char *p = d;
    while(n > 0){
        int k = send(s, p, (int)(n > 65536 ? 65536 : n), 0);
        if(k <= 0) return;
        p += k; n -= (size_t)k;
    }
}
static void http_head(SOCKET s, const char *status, const char *ctype, size_t len){
    char h[512];
    snprintf(h, sizeof h,
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
        "Cache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n",
        status, ctype, (unsigned)len);
    send_all(s, h, strlen(h));
}
static void send_buf(SOCKET s, const char *status, const char *ctype, const void *d, size_t n){
    http_head(s, status, ctype, n);
    if(n) send_all(s, d, n);
}
static void send_text(SOCKET s, const char *status, const char *ctype, const char *txt){
    send_buf(s, status, ctype, txt, strlen(txt));
}
static void send_json_err(SOCKET s, const char *msg){
    Buf b = {0};
    buf_str(&b, "{\"ok\":false,\"error\":\"");
    for(const char *p = msg; *p; p++){
        if(*p=='"' || *p=='\\' || *p=='\n' || *p=='\r'){ buf_str(&b, " "); continue; }
        if((unsigned char)*p < 32){ buf_str(&b, " "); continue; }
        buf_add(&b, p, 1);
    }
    buf_str(&b, "\"}");
    send_buf(s, "200 OK", "application/json; charset=utf-8", b.p, b.n);
    free(b.p);
}

static char *read_file(const char *path, size_t *outLen){
    FILE *f = fopen(path, "rb");
    if(!f) return NULL;
    fseek(f,0,SEEK_END); long sz = ftell(f); fseek(f,0,SEEK_SET);
    if(sz < 0){ fclose(f); return NULL; }
    char *b = malloc((size_t)sz + 1);
    if(!b){ fclose(f); return NULL; }
    size_t rd = fread(b, 1, (size_t)sz, f);
    fclose(f);
    b[rd] = 0;
    if(outLen) *outLen = rd;
    return b;
}

/* calisma klasoru: exe'nin bulundugu yer */
static void exe_dir(char *out, size_t n){
    char p[1024];
    DWORD k = GetModuleFileNameA(NULL, p, (DWORD)sizeof p);
    if(k == 0 || k >= sizeof p){ strcpy(out, "."); return; }
    char *s = strrchr(p, '\\');
    char *s2 = strrchr(p, '/');
    if(s2 > s) s = s2;
    if(s) *s = 0;
    snprintf(out, n, "%s", p);
}

static char g_preset[1600], g_sheet[1600], g_stem[1600], g_json[1600], g_preview[1600];
static char g_work[1024];
/* preset/rapor dosyalarinin yazildigi klasor (ayarlardan degistirilebilir) */
static char g_outdir[1024];
/* son analizin dosya adlari (arayuzde "kaydedildi" bilgisi icin) */
static char g_presetFile[600], g_sheetFile[600], g_stemFile[600], g_outdirUsed[1024];
static int g_have_ffmpeg = 0, g_have_ytdlp = 0;

/* UTF-8 metni yerel kod sayfasina cevir (Explorer'da dogru gorunmesi icin).
 * Arayuz UTF-8 gonderir, dosya adlari Windows'ta ANSI/CP1254 olmali. */
static void utf8_to_local(const char *in, char *out, size_t outn){
    if(!in || !in[0]){ if(outn) out[0] = 0; return; }
    wchar_t w[1200];
    int n = MultiByteToWideChar(CP_UTF8, 0, in, -1, w, 1200);
    if(n <= 0){
        /* UTF-8 degilse oldugu gibi kopyala */
        snprintf(out, outn, "%s", in);
        return;
    }
    int k = WideCharToMultiByte(CP_ACP, 0, w, -1, out, (int)outn, NULL, NULL);
    if(k <= 0) snprintf(out, outn, "%s", in);
}

/* yerel kod sayfasi -> UTF-8 (JSON hep UTF-8) */
static void local_to_utf8(const char *in, char *out, size_t outn){
    if(!in || !in[0]){ if(outn) out[0] = 0; return; }
    wchar_t w[1600];
    int n = MultiByteToWideChar(CP_ACP, 0, in, -1, w, 1600);
    if(n <= 0){ snprintf(out, outn, "%s", in); return; }
    int k = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)outn, NULL, NULL);
    if(k <= 0) snprintf(out, outn, "%s", in);
}

/* JSON metin kacisi (ters bolu ve tirnak) */
static void json_escape_str(const char *s, char *out, size_t n){
    size_t j = 0;
    for(size_t i = 0; s[i] && j + 2 < n; i++){
        if(s[i]=='\\' || s[i]=='"'){ out[j++]='\\'; out[j++]=s[i]; }
        else if((unsigned char)s[i] < 32) out[j++] = ' ';
        else out[j++] = s[i];
    }
    out[j] = 0;
}

/* klasoru (ara klasorleriyle) olustur; var/basarili ise 1 */
static int make_dirs(const char *path){
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s", path);
    for(char *p = tmp + 1; *p; p++){
        if(*p=='\\' || *p=='/'){
            char keep = *p; *p = 0;
            DWORD a = GetFileAttributesA(tmp);
            if(a == INVALID_FILE_ATTRIBUTES) CreateDirectoryA(tmp, NULL);
            *p = keep;
        }
    }
    DWORD a = GetFileAttributesA(tmp);
    if(a == INVALID_FILE_ATTRIBUTES) CreateDirectoryA(tmp, NULL);
    a = GetFileAttributesA(tmp);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

/* ayar dosyasi: <work>\ayarlar.txt  ("cikti=<klasor>" satiri) */
static void settings_path(char *out, size_t n){ snprintf(out, n, "%s\\ayarlar.txt", g_work); }

static void settings_load(void){
    char p[1200]; settings_path(p, sizeof p);
    FILE *f = fopen(p, "rb");
    if(!f) return;
    char line[1200];
    while(fgets(line, sizeof line, f)){
        char *eq = strchr(line, '=');
        if(!eq) continue;
        *eq = 0;
        char *v = eq + 1;
        size_t l = strlen(v);
        while(l && (v[l-1]=='\r' || v[l-1]=='\n' || v[l-1]==' ' || v[l-1]=='\t')) v[--l] = 0;
        if(!strcmp(line, "cikti") && v[0]){
            snprintf(g_outdir, sizeof g_outdir, "%s", v);
        }
    }
    fclose(f);
}

static int settings_save(void){
    char p[1200]; settings_path(p, sizeof p);
    FILE *f = fopen(p, "wb");
    if(!f) return 0;
    fprintf(f, "cikti=%s\r\n", g_outdir);
    fclose(f);
    return 1;
}

/* ------------------------------------------------------------------ */
typedef struct {
    char name[128];
    char filename[512];
    const char *data;
    size_t len;
} Part;

static int parse_multipart(const char *body, size_t blen, const char *boundary,
                           Part *parts, int maxParts){
    char delim[256];
    snprintf(delim, sizeof delim, "--%s", boundary);
    size_t dl = strlen(delim);
    int np = 0;
    const char *p = body;
    const char *end = body + blen;
    while(np < maxParts){
        const char *d = NULL;
        for(const char *q = p; q + dl <= end; q++)
            if(!memcmp(q, delim, dl)){ d = q; break; }
        if(!d) break;
        const char *head = d + dl;
        if(head + 2 <= end && head[0]=='-' && head[1]=='-') break;
        if(head + 2 <= end && head[0]=='\r' && head[1]=='\n') head += 2;
        const char *hdrEnd = NULL;
        for(const char *q = head; q + 4 <= end; q++)
            if(!memcmp(q, "\r\n\r\n", 4)){ hdrEnd = q; break; }
        if(!hdrEnd) break;
        Part *pt = &parts[np];
        memset(pt, 0, sizeof *pt);
        const char *nm = NULL, *fn = NULL;
        for(const char *q = head; q < hdrEnd; q++){
            if(q + 20 < hdrEnd && !strncasecmp(q, "Content-Disposition", 19)){
                const char *a = strstr(q, "name=\"");
                if(a && a < hdrEnd){ a += 6; nm = a; }
                const char *b = strstr(q, "filename=\"");
                if(b && b < hdrEnd){ b += 10; fn = b; }
                break;
            }
        }
        if(nm){
            const char *e = memchr(nm, '"', (size_t)(hdrEnd-nm));
            size_t l = e ? (size_t)(e-nm) : 0;
            if(l > sizeof pt->name - 1) l = sizeof pt->name - 1;
            memcpy(pt->name, nm, l); pt->name[l] = 0;
        }
        if(fn){
            const char *e = memchr(fn, '"', (size_t)(hdrEnd-fn));
            size_t l = e ? (size_t)(e-fn) : 0;
            if(l > sizeof pt->filename - 1) l = sizeof pt->filename - 1;
            memcpy(pt->filename, fn, l); pt->filename[l] = 0;
        }
        const char *dstart = hdrEnd + 4;
        const char *next = NULL;
        char nl[260];
        snprintf(nl, sizeof nl, "\r\n--%s", boundary);
        size_t nll = strlen(nl);
        for(const char *q = dstart; q + nll <= end; q++)
            if(!memcmp(q, nl, nll)){ next = q; break; }
        if(!next) next = end;
        pt->data = dstart;
        pt->len = (size_t)(next - dstart);
        np++;
        p = next + 2;
    }
    return np;
}

static const char *part_val(Part *ps, int n, const char *name){
    for(int i=0;i<n;i++) if(!strcmp(ps[i].name, name)) return ps[i].data;
    return NULL;
}
static int part_flag(Part *ps, int n, const char *name){
    const char *v = part_val(ps, n, name);
    return v && (v[0]=='1' || v[0]=='t' || v[0]=='T');
}
static void part_str(Part *ps, int n, const char *name, char *out, size_t outn){
    for(int i=0;i<n;i++) if(!strcmp(ps[i].name, name)){
        size_t l = ps[i].len; if(l > outn-1) l = outn-1;
        memcpy(out, ps[i].data, l); out[l] = 0;
        while(l && (out[l-1]=='\r'||out[l-1]=='\n'||out[l-1]==' ')) out[--l]=0;
        return;
    }
    out[0] = 0;
}

/* ------------------------------------------------------------------ */

static void safe_name(const char *in, char *out, size_t n){
    size_t j = 0;
    for(size_t i=0; in[i] && j+1 < n; i++){
        unsigned char c = (unsigned char)in[i];
        if(isalnum(c) || c==' ' || c=='-' || c=='_' || c=='+' || c=='(' || c==')' || c=='.')
            out[j++] = (char)c;
    }
    out[j] = 0;
    if(!out[0]) strcpy(out, "ton");
}

/* harici programi calistir; cikis kodunu ve cikti metnini dondurur */
static DWORD run_capture(const char *cmd, Buf *log){
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rd, wr;
    if(!CreatePipe(&rd, &wr, &sa, 0)) return (DWORD)-1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si; PROCESS_INFORMATION pi;
    memset(&si,0,sizeof si); si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr; si.hStdError = wr; si.hStdInput = NULL;
    memset(&pi,0,sizeof pi);
    char *cmdline = strdup(cmd);
    BOOL ok = CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, g_work, &si, &pi);
    free(cmdline);
    CloseHandle(wr);
    if(!ok){ CloseHandle(rd); return (DWORD)-1; }
    char tmp[4096]; DWORD got = 0;
    while(ReadFile(rd, tmp, sizeof tmp, &got, NULL) && got > 0) buf_add(log, tmp, got);
    WaitForSingleObject(pi.hProcess, 600000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(rd); CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return code;
}

/* ------------------------------------------------------------------ */
/* Internet arastirmasi (--research)                                    */
/* Sunucudaki tonx.exe -research videoyu arar, baslik/kanal/aciklama    */
/* toplar, gain / amfi ipuclarini cikarir ve --ref dosyasi yazar.       */
/* ------------------------------------------------------------------ */

/* metinde "gain 6/10", "gain: 0.6", "drive 7" gibi ifadeleri bul */
static int scan_gain_value(const char *v, double *out){
    double g = atof(v);
    if(g <= 0) return 0;
    const char *sl = strchr(v, '/');
    if(sl && g > 1.0){                    /* 6/10 gibi */
        double d = atof(sl+1);
        if(d > 1){ g = g/d; }
    } else if(g > 1.0 && g <= 10.0) g /= 10.0;
    else if(g > 10.0 && g <= 100.0) g /= 100.0;
    if(g < 0) g = 0;
    if(g > 1) g = 1;
    *out = g;
    return 1;
}

static int research_scan(FILE *f, const char *text, int *gains, double *gsum, int *amphs, char ampList[][96]){
    char line[4096];
    (void)f;
    for(const char *q = text; *q; ){
        const char *e = strchr(q, '\n');
        size_t n = e ? (size_t)(e-q) : strlen(q);
        if(e && n && q[n-1] == '\r') n--;
        if(n > sizeof line - 1) n = sizeof line - 1;
        memcpy(line, q, n); line[n] = 0;
        char *lp = line;
        for(char *c = line; *c; c++) *c = (char)tolower((unsigned char)*c);
        /* gain / drive anahtar kelimeleri */
        static const char *keys[] = {"gain", "drive", "distortion"};
        for(int k = 0; k < 3; k++){
            char *h = lp;
            while((h = strstr(h, keys[k])) != NULL){
                /* "driveway", "distorted" gibi kelimeleri at */
                if(k==1 && h[5] && ((h[5]>='a'&&h[5]<='z'))){ h += 5; continue; }
                char *v = h + strlen(keys[k]);
                while(*v==' '||*v=='=') v++;
                if(*v==':' || *v=='-') { v++; while(*v==' ') v++; }
                double g;
                /* sadece "gain 6" / "gain 6/10" / "gain: 0.6" gibi acik ifadeler */
                if((*v >= '0' && *v <= '9') && (h[strlen(keys[k])] == ' ' || h[strlen(keys[k])] == ':' ||
                                                h[strlen(keys[k])] == '=' )){
                    if(scan_gain_value(v, &g) && g > 0.02 && g < 0.99){ (*gains)++; *gsum += g; }
                }
                h += strlen(keys[k]);
            }
        }
        /* amfi ipuclari */
        static const char *amps[] = {"5150","6505","peavey","recto","rectifier","dual rec","marshall",
                                     "jcm800","jcm 800","2204","plexi","vox","ac30","ac15","fender",
                                     "deluxe","twin","revv","mesa","boogie","mark","badonk","fuzz",
                                     "big muff","stoner","svt","bass amp","grammatico","diezel","orange"};
        for(unsigned a = 0; a < sizeof amps/sizeof amps[0]; a++){
            char *h = lp;
            while((h = strstr(h, amps[a])) != NULL){
                int dup = 0;
                for(int i = 0; i < *amphs; i++) if(!strcmp(ampList[i], amps[a])){ dup = 1; break; }
                if(!dup && *amphs < 32){
                    snprintf(ampList[*amphs], 96, "%s", amps[a]);
                    (*amphs)++;
                }
                h += strlen(amps[a]);
            }
        }
        if(!e) break;
        q = e + 1;
    }
    return 1;
}

/* research yap ve ref dosyasi yaz. 1 = referans bulundu */
static int do_research(const char *query, const char *refOut){
    if(!g_have_ytdlp) return 0;
    char sPath[4096], mPath[4096];
    snprintf(sPath, sizeof sPath, "%s\\research_search.txt", g_work);
    snprintf(mPath, sizeof mPath, "%s\\research_meta.txt", g_work);
    char cmd[6144];
    Buf log = {0,0};

    /* 1) video ara (sadece arama, indirme yok) */
    (void)sPath;
    snprintf(cmd, sizeof cmd,
        "\"%s\\tools\\yt-dlp.exe\" --no-playlist --skip-download --print \"%%(title)s\" "
        "--print \"%%(uploader)s\" --print \"%%(description)s\" \"ytsearch3:%s\"",
        g_work, query);
    fprintf(stderr,"[research] cmd: %.400s\n", cmd); fflush(stderr);
    run_capture(cmd, &log);
    fprintf(stderr,"[research] cikti: %.300s\n", log.p ? log.p : "(bos)"); fflush(stderr);
    /* yt-dlp'nin WARNING/ERROR satirlarini at */
    char *sb = log.p;
    if(sb){
        char *src = sb, *dst = sb;
        while(*src){
            char *e = strchr(src, '\n');
            size_t n = e ? (size_t)(e-src+1) : strlen(src);
            int skip = (!strncmp(src,"WARNING",7) || !strncmp(src,"ERROR",5) || !strncmp(src,"[youtube]",9));
            if(!skip){ memmove(dst, src, n); dst += n; }
            if(!e) break;
            src = e + 1;
        }
        *dst = 0;
    }
    size_t sl = sb ? strlen(sb) : 0;
    if(!sb || sl < 10){ if(sb) free(sb); return 0; }

    int gains = 0, amphs = 0;
    double gsum = 0;
    static char ampList[32][96];
    /* WARNING satirlarini at: sadece yt-dlp'nin ilk 4096 bayti log'ta olabilir,
     * baslik/aciklama one geldigi icin filtreleme gerekmiyor. */
    research_scan(NULL, sb, &gains, &gsum, &amphs, ampList);
    fprintf(stderr,"[research] tarama: %d gain, %d amfi\n", gains, amphs); fflush(stderr);

    /* 2) ilk video aciklamasini cek (daha ayrintili) */
    char firstTitle[300] = {0};
    if(sl > 0){
        size_t i = 0;
        while(sb[i] && sb[i] != '\n' && sb[i] != '\r' && i < sizeof firstTitle-1){ firstTitle[i] = sb[i]; i++; }
        firstTitle[i] = 0;
    }
    if(firstTitle[0]){
        (void)mPath;
        snprintf(cmd, sizeof cmd,
            "\"%s\\tools\\yt-dlp.exe\" --no-playlist --skip-download --print \"%%(description)s\" "
            "\"ytsearch1:%s\"", g_work, firstTitle);
        Buf log2 = {0,0};
        run_capture(cmd, &log2);
        if(log2.p){ research_scan(NULL, log2.p, &gains, &gsum, &amphs, ampList); free(log2.p); }
    }

    FILE *rf = fopen(refOut, "wb");
    if(!rf){ if(sb) free(sb); return 0; }
    fprintf(rf, "# TONX research: %s\n", query);
    if(firstTitle[0]) fprintf(rf, "# video: %s\n", firstTitle);
    if(gains) fprintf(rf, "gain=%.3f\n", gsum/gains);
    for(int a = 0; a < amphs; a++) fprintf(rf, "amp=%s\n", ampList[a]);
    fclose(rf);
    free(sb);
    printf("[research] %d gain, %d amfi ipucu -> %s\n", gains, amphs, refOut);
    fflush(stdout);
    return (gains || amphs);
}

/* ------------------------------------------------------------------ */
static void handle_analyze(SOCKET s, const char *body, size_t blen, const char *ctype){
    const char *b = strstr(ctype, "boundary=");
    if(!b){ send_json_err(s, "multipart siniri bulunamadi"); return; }
    b += 9;
    char boundary[200]; size_t bi = 0;
    if(*b == '"'){ b++; while(*b && *b != '"' && bi < sizeof boundary-1) boundary[bi++] = *b++; }
    else { while(*b && *b != ';' && *b != '\r' && bi < sizeof boundary-1) boundary[bi++] = *b++; }
    boundary[bi] = 0;
    if(!bi){ send_json_err(s, "gecersiz sinir"); return; }

    Part parts[16];
    int np = parse_multipart(body, blen, boundary, parts, 16);
    if(np <= 0){ send_json_err(s, "form verisi okunamadi"); return; }

    char base[600];
    char inp[1500], hlx[1500], sh[1500], stw[1500], js[1500], srcwav[1500];
    Buf log = {0};

    char url[1024], songq[300], songL[300];
    part_str(parts, np, "url", url, sizeof url);
    part_str(parts, np, "song", songq, sizeof songq);
    for(char *c = songq; *c; c++) if(*c=='"' || *c=='&' || *c=='|' || *c=='<' || *c=='>' || *c=='%' || *c=='\n' || *c=='\r') *c = ' ';
    utf8_to_local(songq, songL, sizeof songL);
    snprintf(songq, sizeof songq, "%s", songL);

    if(songq[0]){
        /* ---------- sarki adi: ses yok ---------- */
        snprintf(base, sizeof base, "song_%lu", (unsigned long)time(NULL));
        srcwav[0] = 0;
        printf("[sarki] %s\n", songq); fflush(stdout);
    } else if(url[0]){
        /* ---------- YouTube / baglanti ---------- */
        if(!g_have_ytdlp){ send_json_err(s, "YouTube icin tools\\yt-dlp.exe gerekli (klasorde yok)"); return; }
        if(strncmp(url, "http://", 7) && strncmp(url, "https://", 8)){
            send_json_err(s, "Baglanti http(s) ile baslamali"); return;
        }
        /* basit guvenlik: kabuk anlami olan karakterler yok */
        for(const char *p = url; *p; p++)
            if(*p=='"' || *p=='&' || *p=='|' || *p=='<' || *p=='>' || *p=='\n' || *p=='\r'){
                send_json_err(s, "Baglantida gecersiz karakter var"); return;
            }
        printf("[youtube] %s\n", url); fflush(stdout);
        snprintf(base, sizeof base, "youtube_%lu", (unsigned long)time(NULL));
        snprintf(srcwav, sizeof srcwav, "%s\\%s.wav", g_work, base);
        snprintf(hlx, sizeof hlx, "%s\\%s.hlx", g_work, base);
        snprintf(sh,  sizeof sh,  "%s\\%s_rapor.txt", g_work, base);
        snprintf(stw, sizeof stw, "%s\\%s_gitar_izi.wav", g_work, base);
        snprintf(js,  sizeof js,  "%s\\%s.json", g_work, base);

        char cmd[4096];
        snprintf(cmd, sizeof cmd,
            "\"%s\\tools\\yt-dlp.exe\" -x --audio-format wav --audio-quality 0 --no-playlist "
            "--ffmpeg-location \"%s\\tools\\ffmpeg.exe\" -o \"%s\\download.%%(ext)s\" \"%s\"",
            g_work, g_work, g_work, url);
        DWORD code = run_capture(cmd, &log);
        if(code != 0){
            char msg[900];
            snprintf(msg, sizeof msg, "YouTube indirilemedi (kod %lu). Video ozel/kaldirilmis olabilir veya yt-dlp guncel degil. %.700s",
                     (unsigned long)code, log.p ? log.p : "");
            send_json_err(s, msg); free(log.p); return;
        }
        /* indirilen wav'i bul: klasordeki en yeni .wav */
        char pattern[1600];
        snprintf(pattern, sizeof pattern, "%s\\*.wav", g_work);
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pattern, &fd);
        char newest[1600] = {0};
        FILETIME best = {0,0};
        if(h != INVALID_HANDLE_VALUE){
            do {
                if(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                if(strstr(fd.cFileName, "_gitar_izi")) continue;
                if(!strstr(fd.cFileName, ".")) continue;
                if(CompareFileTime(&fd.ftLastWriteTime, &best) > 0){
                    best = fd.ftLastWriteTime;
                    snprintf(newest, sizeof newest, "%s\\%s", g_work, fd.cFileName);
                }
            } while(FindNextFileA(h, &fd));
            FindClose(h);
        }
        if(!newest[0]){ send_json_err(s, "Indirilen ses dosyasi bulunamadi"); free(log.p); return; }
        snprintf(srcwav, sizeof srcwav, "%s", newest);
        printf("[youtube] indirildi: %s\n", srcwav); fflush(stdout);
    } else {
        /* ---------- dosya yukleme ---------- */
        const char *fdata = NULL; size_t flen = 0;
        char fname[512] = "input.wav";
        for(int i=0;i<np;i++) if(parts[i].filename[0]){
            fdata = parts[i].data; flen = parts[i].len;
            snprintf(fname, sizeof fname, "%s", parts[i].filename);
            break;
        }
        if(!fdata || !flen){ send_json_err(s, "Ses dosyasi veya baglanti gelmedi"); return; }

        char safe[600];
        safe_name(fname, safe, sizeof safe);
        snprintf(base, sizeof base, "%.400s", safe);
        char *dot = strrchr(base, '.');
        char ext[16] = "wav";
        if(dot){ snprintf(ext, sizeof ext, "%s", dot+1); *dot = 0; }
        if(!base[0]) strcpy(base, "ton");

        snprintf(inp, sizeof inp, "%s\\upload_%s.%s", g_work, base, ext);
        FILE *f = fopen(inp, "wb");
        if(!f){ send_json_err(s, "Yuklenen dosya yazilamadi"); return; }
        fwrite(fdata, 1, flen, f);
        fclose(f);
        printf("[yukleme] %s (%.1f MB)\n", fname, flen/1048576.0); fflush(stdout);

        snprintf(hlx, sizeof hlx, "%s\\%s.hlx", g_work, base);
        snprintf(sh,  sizeof sh,  "%s\\%s_rapor.txt", g_work, base);
        snprintf(stw, sizeof stw, "%s\\%s_gitar_izi.wav", g_work, base);
        snprintf(js,  sizeof js,  "%s\\%s.json", g_work, base);

        if(strcasecmp(ext, "wav") != 0){
            /* MP3/M4A/OGG/FLAC... -> WAV (ffmpeg) */
            if(!g_have_ffmpeg){
                char msg[300];
                snprintf(msg, sizeof msg, ".%s dosyasi icin tools\\ffmpeg.exe gerekli (klasorde yok)", ext);
                send_json_err(s, msg); return;
            }
            snprintf(srcwav, sizeof srcwav, "%s\\conv_%s.wav", g_work, base);
            char cmd[4096];
            snprintf(cmd, sizeof cmd,
                "\"%s\\tools\\ffmpeg.exe\" -y -i \"%s\" -vn -ac 2 -ar 44100 -c:a pcm_s16le \"%s\"",
                g_work, inp, srcwav);
            DWORD code = run_capture(cmd, &log);
            if(code != 0){
                char msg[900];
                snprintf(msg, sizeof msg, "Ses dosyasi WAV'a cevrilemedi (kod %lu). %.600s",
                         (unsigned long)code, log.p ? log.p : "");
                send_json_err(s, msg); free(log.p); return;
            }
            printf("[ffmpeg] cevrildi: %s\n", srcwav); fflush(stdout);
        } else {
            snprintf(srcwav, sizeof srcwav, "%s", inp);
        }
    }

    char name[300], dev[64], subdir[200], nameL[300], research[300], style[32], styleArg[64];
    int refReady = 0;
    part_str(parts, np, "research", research, sizeof research);
    if(songq[0] && !research[0]) snprintf(research, sizeof research, "%s guitar amp tone settings", songq);
    if(research[0]){
        char refPath[1200];
        snprintf(refPath, sizeof refPath, "%s\\research_ref.txt", g_work);
        int found = do_research(research, refPath);
        refReady = found;
        printf("[research] '%s' -> found=%d\n", research, found); fflush(stdout);
    }
    part_str(parts, np, "name", name, sizeof name);
    part_str(parts, np, "device", dev, sizeof dev);
    part_str(parts, np, "style", style, sizeof style);
    styleArg[0] = 0;
    if(!name[0]) snprintf(name, sizeof name, "Toanest %s", base);
    utf8_to_local(name, nameL, sizeof nameL);
    snprintf(name, sizeof name, "%s", nameL);
    if(!dev[0]) strcpy(dev, "hxstomp");

    /* cikti klasoru: <g_outdir>\<preset adi>. Klasor yoksa olusturulur.
     * subdir bossa preset adi kullanilir; preset adi da bossa zaman damgasi. */
    char target[1200];
    {
        char leaf[300];
        if(subdir[0]){
            char subL[200];
            utf8_to_local(subdir, subL, sizeof subL);
            snprintf(subdir, sizeof subdir, "%s", subL);
            size_t j = 0;
            for(size_t i = 0; subdir[i] && j+1 < sizeof leaf; i++){
                unsigned char ch = (unsigned char)subdir[i];
                leaf[j++] = (ch=='<'||ch=='>'||ch==':'||ch=='"'||ch=='/'||ch=='\\'||ch=='|'||ch=='?'||ch=='*') ? '_' : (char)ch;
            }
            leaf[j] = 0;
        } else {
            size_t j = 0;
            for(size_t i = 0; name[i] && j+1 < sizeof leaf; i++){
                unsigned char ch = (unsigned char)name[i];
                leaf[j++] = (ch=='<'||ch=='>'||ch==':'||ch=='"'||ch=='/'||ch=='\\'||ch=='|'||ch=='?'||ch=='*') ? '_' : (char)ch;
            }
            leaf[j] = 0;
        }
        while(strlen(leaf) && leaf[strlen(leaf)-1]==' ') leaf[strlen(leaf)-1] = 0;
        if(!leaf[0]) snprintf(leaf, sizeof leaf, "ton_%lu", (unsigned long)time(NULL));
        snprintf(target, sizeof target, "%s\\%s", g_outdir, leaf);
        if(!make_dirs(target)){
            char msg[1400];
            snprintf(msg, sizeof msg, "Cikti klasoru olusturulamadi: %.900s", target);
            send_json_err(s, msg); return;
        }
        printf("[cikti] %s\n", target); fflush(stdout);
    }

    /* tonx.exe: CreateProcess ilk tirnak blogunu program adi sayar */
    char shortPath[1024] = {0};
    DWORD sp = srcwav[0] ? GetShortPathNameA(srcwav, shortPath, (DWORD)sizeof shortPath) : 0;
    const char *useIn = (sp > 0 && sp < sizeof shortPath) ? shortPath : srcwav;
    char inArg[1700];
    if(songq[0]) snprintf(inArg, sizeof inArg, "-song \"%s\"", songq);
    else         snprintf(inArg, sizeof inArg, "\"%s\"", useIn);

    /* dosya adlari: preset <base>.hlx, yaninda rapor/json/gitar izi */
    {
        int isPlug = !strcmp(dev,"gojira") || !strcmp(dev,"petrucci") || !strcmp(dev,"henson");
        snprintf(hlx, sizeof hlx, "%s\\%s.%s", target, base, isPlug ? "xml" : "hlx");
    }
    snprintf(sh,  sizeof sh,  "%s\\%s_rapor.txt", target, base);
    snprintf(stw, sizeof stw, "%s\\%s_gitar_izi.wav", target, base);
    snprintf(js,  sizeof js,  "%s\\%s.json", target, base);

    char cmd[8192];
    snprintf(cmd, sizeof cmd,
        "\"%s\\tonx.exe\" %s -o \"%s\" -n \"%s\" -dev %s%s -sheet \"%s\" -json \"%s\"%s%s%s",
        g_work, inArg, hlx, name, dev, styleArg, sh, js,
        part_flag(parts, np, "ir") ? " -ir" : "",
        part_flag(parts, np, "stem") ? " -wav" : "",
        refReady ? " -ref \"research_ref.txt\"" : "");
    if(part_flag(parts, np, "stem") && !songq[0])
        snprintf(cmd, sizeof cmd,
            "\"%s\\tonx.exe\" %s -o \"%s\" -n \"%s\" -dev %s%s -sheet \"%s\" -json \"%s\"%s -wav \"%s\"%s",
            g_work, inArg, hlx, name, dev, styleArg, sh, js,
            part_flag(parts, np, "ir") ? " -ir" : "", stw,
            refReady ? " -ref \"research_ref.txt\"" : "");

    printf("[calistir] %s\n", cmd); fflush(stdout);
    DWORD code = run_capture(cmd, &log);
    if(log.p){ printf("%s\n", log.p); fflush(stdout); }

    if(code != 0){
        char msg[1024];
        snprintf(msg, sizeof msg, "tonx.exe hata kodu %lu dondurdu. %.800s", (unsigned long)code,
                 log.p ? log.p : "");
        send_json_err(s, msg); free(log.p); return;
    }

    size_t jl = 0;
    char *jb = read_file(js, &jl);
    if(!jb){ send_json_err(s, "JSON rapor yazilmadi"); free(log.p); return; }

    /* dinleme ornegi: gitar izinden (yoksa kaynaktan) ilk 30 saniye.
     * Gitar izi istenmese de dinleme icin kaynaktan ornek cikarilir. */
    g_preview[0] = 0;
    if(g_have_ffmpeg && srcwav[0]){
        const char *from = (part_flag(parts, np, "stem") && stw[0]) ? stw : srcwav;
        snprintf(g_preview, sizeof g_preview, "%s\\preview_%s.wav", g_work, base);
        Buf plog = {0};
        char pcmd[2048];
        snprintf(pcmd, sizeof pcmd,
            "\"%s\\tools\\ffmpeg.exe\" -y -t 30 -i \"%s\" -ac 1 -ar 22050 -c:a pcm_s16le \"%s\"",
            g_work, from, g_preview);
        if(run_capture(pcmd, &plog) != 0) g_preview[0] = 0;
        free(plog.p);
    }

    snprintf(g_preset, sizeof g_preset, "%s", hlx);
    snprintf(g_sheet,  sizeof g_sheet,  "%s", sh);
    snprintf(g_stem,   sizeof g_stem,   "%s", part_flag(parts, np, "stem") ? stw : "");
    snprintf(g_json,   sizeof g_json,   "%s", js);
    {
        const char *b1 = strrchr(hlx,'\\'); b1 = b1 ? b1+1 : hlx;
        const char *b2 = strrchr(sh,'\\');  b2 = b2 ? b2+1 : sh;
        const char *b3 = strrchr(stw,'\\'); b3 = b3 ? b3+1 : stw;
        snprintf(g_presetFile, sizeof g_presetFile, "%s", b1);
        snprintf(g_sheetFile,  sizeof g_sheetFile,  "%s", b2);
        snprintf(g_stemFile,   sizeof g_stemFile,   "%s", b3);
        snprintf(g_outdirUsed, sizeof g_outdirUsed, "%s", target);
    }

    /* arayuze "nereye kaydedildi" bilgisini de ekle */
    {
        char od[2400], pf[1200], sf[1200], wf[1200], tu[2400];
        utf8_to_local("", tu, sizeof tu);      /* no-op, tip ayni kalsin */
        local_to_utf8(g_outdirUsed, tu, sizeof tu);
        json_escape_str(tu, od, sizeof od);
        json_escape_str(g_presetFile, pf, sizeof pf);
        json_escape_str(g_sheetFile,  sf, sizeof sf);
        json_escape_str(g_stemFile,   wf, sizeof wf);
        char extra[6400];
        snprintf(extra, sizeof extra,
                 ",\n  \"saved\": { \"folder\": \"%s\", \"presetFile\": \"%s\", \"sheetFile\": \"%s\", \"stemFile\": \"%s\" }\n}\n",
                 od, pf, sf, wf);
        size_t el = strlen(extra);
        /* jb sonundaki "}\n" yerine extra yaz */
        size_t cut = jl;
        while(cut > 0 && (jb[cut-1]=='\n' || jb[cut-1]=='\r' || jb[cut-1]==' ')) cut--;
        if(cut > 0 && jb[cut-1]=='}') cut--;
        char *nj = malloc(cut + el + 2);
        if(nj){
            memcpy(nj, jb, cut);
            memcpy(nj + cut, extra, el);
            nj[cut + el] = 0;
            send_buf(s, "200 OK", "application/json; charset=utf-8", nj, cut + el);
            free(nj);
        } else {
            send_buf(s, "200 OK", "application/json; charset=utf-8", jb, jl);
        }
    }
    free(jb); free(log.p);
    printf("[bitti] %s\n", hlx); fflush(stdout);
}

/* ------------------------------------------------------------------ */
static void handle(SOCKET c){
    Buf head = {0};
    char tmp[8192];
    size_t need = 0;
    for(;;){
        int k = recv(c, tmp, sizeof tmp, 0);
        if(k <= 0) break;
        buf_add(&head, tmp, (size_t)k);
        char *he = head.p ? strstr(head.p, "\r\n\r\n") : NULL;
        if(he){ need = (size_t)(he - head.p) + 4; break; }
        if(head.n > 65536) break;
    }
    if(!head.p){ free(head.p); return; }

    char method[16] = {0}, path[2048] = {0};
    sscanf(head.p, "%15s %2047s", method, path);
    char *q = strchr(path, '?'); if(q) *q = 0;

    size_t clen = 0;
    {
        const char *p = head.p;
        while((p = strstr(p, "\r\n"))){
            p += 2;
            if(!strncasecmp(p, "Content-Length:", 15)){ clen = (size_t)strtoul(p+15, NULL, 10); break; }
            if(p[0]=='\r') break;
        }
    }
    char *ctype = NULL;
    {
        const char *p = head.p;
        while((p = strstr(p, "\r\n"))){
            p += 2;
            if(!strncasecmp(p, "Content-Type:", 13)){
                const char *v = p + 13; while(*v==' ') v++;
                const char *e = strstr(v, "\r\n");
                size_t l = e ? (size_t)(e-v) : strlen(v);
                ctype = malloc(l+1); memcpy(ctype, v, l); ctype[l] = 0;
                break;
            }
            if(p[0]=='\r') break;
        }
    }

    char *body = NULL;
    if(clen){
        if(clen > MAXBODY){ send_json_err(c, "Dosya cok buyuk (400 MB siniri)"); free(head.p); free(ctype); return; }
        body = malloc(clen + 1);
        size_t have = head.n > need ? head.n - need : 0;
        if(have > clen) have = clen;
        if(have && body) memcpy(body, head.p + need, have);
        size_t gotTotal = have;
        while(body && gotTotal < clen){
            int k = recv(c, body + gotTotal, (int)((clen - gotTotal) > 65536 ? 65536 : (clen - gotTotal)), 0);
            if(k <= 0) break;
            gotTotal += (size_t)k;
        }
        if(body) body[gotTotal] = 0;
    }

    if(!strcmp(method, "GET")){
        if(!strcmp(path, "/api/ping")){
            char jd[2400], je[2400], tu[2400];
            local_to_utf8(g_outdir, tu, sizeof tu);
            json_escape_str(tu, jd, sizeof jd);
            json_escape_str(g_work, je, sizeof je);
            char j[4096];
            snprintf(j, sizeof j, "{\"ok\":true,\"version\":\"0.5\",\"tools\":{\"ffmpeg\":%s,\"ytdlp\":%s},"
                     "\"outdir\":\"%s\",\"workdir\":\"%s\"}",
                     g_have_ffmpeg ? "true" : "false", g_have_ytdlp ? "true" : "false", jd, je);
            send_text(c, "200 OK", "application/json", j);
        } else if(!strncmp(path, "/api/research", 13)){
            /* dis referans arastirmasi: ?q=<sorgu> */
            const char *q = strstr(head.p, "q=");
            char query[600] = {0}, refOut[1200];
            if(q){
                q += 2;
                size_t j = 0;
                for(size_t i = 0; q[i] && q[i] != ' ' && q[i] != '&' && j+1 < sizeof query; i++){
                    if(q[i] == '+' || q[i] == '%'){          /* basit cozumleme */
                        if(q[i] == '+' ){ query[j++] = ' '; continue; }
                        int hi = 0, lo = 0, ok = 0;
                        if(i+2 < sizeof query && sscanf(q+i+1, "%2x", &hi) == 1) ok = 1;
                        if(ok){ query[j++] = (char)hi; i += 2; continue; }
                        continue;
                    }
                    query[j++] = q[i];
                }
                query[j] = 0;
            }
            snprintf(refOut, sizeof refOut, "%s\\research_ref.txt", g_work);
            int found = query[0] ? do_research(query, refOut) : 0;
            char jq[1400]; json_escape_str(query, jq, sizeof jq);
            char j[2048];
            snprintf(j, sizeof j, "{\"ok\":true,\"query\":\"%s\",\"found\":%s,\"refFile\":\"%s\"}",
                     jq, found ? "true" : "false", found ? "research_ref.txt" : "");
            send_text(c, "200 OK", "application/json; charset=utf-8", j);
        } else if(!strcmp(path, "/api/settings") && !strcmp(method, "GET")){
            char jd[2400], tu[2400];
            local_to_utf8(g_outdir, tu, sizeof tu);
            json_escape_str(tu, jd, sizeof jd);
            char j[2600];
            snprintf(j, sizeof j, "{\"ok\":true,\"outdir\":\"%s\"}", jd);
            send_text(c, "200 OK", "application/json; charset=utf-8", j);
        } else if(!strcmp(path, "/api/openfolder")){
            ShellExecuteA(NULL, "open", g_outdir, NULL, NULL, SW_SHOWNORMAL);
            send_text(c, "200 OK", "application/json", "{\"ok\":true}");
        } else if(!strcmp(path, "/api/download") || !strcmp(path, "/api/preview")){
            int isPreview = !strcmp(path, "/api/preview");
            char kind = 'h';
            const char *k = strstr(head.p, "kind=");
            if(k) kind = k[5];
            const char *inf = strstr(head.p, "inline=1");
            int inl = isPreview || inf != NULL;
            const char *p;
            if(isPreview) p = g_preview;
            else p = (kind=='r') ? g_sheet : (kind=='w') ? g_stem : (kind=='j') ? g_json : g_preset;
            if(!p || !p[0]){ send_text(c, "404 Not Found", "text/plain", "dosya yok"); }
            else {
                size_t n = 0; char *d = read_file(p, &n);
                if(!d) send_text(c, "404 Not Found", "text/plain", "dosya okunamadi");
                else {
                    const char *ct = "application/octet-stream";
                    if(kind=='h') ct = "application/json";
                    else if(kind=='j') ct = "application/json";
                    else if(kind=='r') ct = "text/plain; charset=utf-8";
                    else if(kind=='w') ct = "audio/wav";
                    if(inl){
                        char h[512];
                        snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
                                 "Content-Disposition: inline\r\nConnection: close\r\n\r\n", ct, (unsigned)n);
                        send_all(c, h, strlen(h));
                        send_all(c, d, n);
                    } else {
                        const char *fn = strrchr(p, '\\'); fn = fn ? fn+1 : p;
                        char h[2048];
                        snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
                                 "Content-Disposition: attachment; filename=\"%.300s\"\r\nConnection: close\r\n\r\n",
                                 ct, (unsigned)n, fn);
                        send_all(c, h, strlen(h));
                        send_all(c, d, n);
                    }
                    free(d);
                }
            }
        } else if(!strcmp(path, "/") || !strcmp(path, "/index.html")){
            char p[1200]; snprintf(p, sizeof p, "%s\\ui\\index.html", g_work);
            size_t n = 0; char *d = read_file(p, &n);
            if(!d) send_text(c, "404 Not Found", "text/plain; charset=utf-8",
                             "ui/index.html bulunamadi. tonx_server.exe ile ayni klasorde 'ui' klasoru olmali.");
            else { send_buf(c, "200 OK", "text/html; charset=utf-8", d, n); free(d); }
        } else {
            send_text(c, "404 Not Found", "text/plain", "yok");
        }
    } else if(!strcmp(method, "POST") && !strcmp(path, "/api/settings")){
        /* cikti klasoru ayari: govde "outdir=<klasor>" (form) veya JSON degil */
        char val[1200] = {0};
        if(body){
            if(!strncmp(body, "outdir=", 7)){
                snprintf(val, sizeof val, "%s", body + 7);
            } else {
                const char *k = strstr(body, "\"outdir\"");
                if(k){
                    k = strchr(k + 8, ':');
                    if(k){ k++; while(*k==' '||*k=='\t') k++;
                        if(*k=='"'){ k++; size_t i=0; while(*k && *k!='"' && i<sizeof val-1) val[i++]=*k++; val[i]=0; }
                    }
                }
            }
        }
        /* URL kodlamasini coz (%20 vb.) */
        char dec[1200]; size_t di = 0;
        for(size_t i=0; val[i] && di+1 < sizeof dec; i++){
            if(val[i]=='%' && isxdigit((unsigned char)val[i+1]) && isxdigit((unsigned char)val[i+2])){
                char hx[3] = { val[i+1], val[i+2], 0 };
                dec[di++] = (char)strtol(hx, NULL, 16); i += 2;
            } else if(val[i]=='+') dec[di++] = ' ';
            else dec[di++] = val[i];
        }
        dec[di] = 0;
        char decL[1200];
        utf8_to_local(dec, decL, sizeof decL);
        snprintf(dec, sizeof dec, "%s", decL);
        if(!dec[0]){ send_json_err(c, "Klasor yolu bos"); }
        else if(!make_dirs(dec)){ send_json_err(c, "Klasor olusturulamadi / yazilamiyor"); }
        else {
            snprintf(g_outdir, sizeof g_outdir, "%s", dec);
            settings_save();
            char jd[2400], tu[2400];
            local_to_utf8(g_outdir, tu, sizeof tu);
            json_escape_str(tu, jd, sizeof jd);
            char j[2600];
            snprintf(j, sizeof j, "{\"ok\":true,\"outdir\":\"%s\"}", jd);
            send_text(c, "200 OK", "application/json; charset=utf-8", j);
            printf("[ayar] cikti klasoru: %s\n", g_outdir); fflush(stdout);
        }
    } else if(!strcmp(method, "POST") && !strcmp(path, "/api/analyze")){
        if(!body || !ctype) send_json_err(c, "govde yok");
        else handle_analyze(c, body, clen, ctype);
    } else {
        send_text(c, "405 Method Not Allowed", "text/plain", "desteklenmiyor");
    }

    free(body); free(ctype); free(head.p);
}

int main(int argc, char **argv){
    (void)argc; (void)argv;
    exe_dir(g_work, sizeof g_work);

    {
        char p[1200];
        snprintf(p, sizeof p, "%s\\tools\\ffmpeg.exe", g_work);
        FILE *f = fopen(p, "rb"); if(f){ g_have_ffmpeg = 1; fclose(f); }
        snprintf(p, sizeof p, "%s\\tools\\yt-dlp.exe", g_work);
        f = fopen(p, "rb"); if(f){ g_have_ytdlp = 1; fclose(f); }
    }

    WSADATA wsa;
    if(WSAStartup(MAKEWORD(2,2), &wsa) != 0){ printf("WSAStartup hatasi\n"); return 1; }

    SOCKET ls = socket(AF_INET, SOCK_STREAM, 0);
    if(ls == INVALID_SOCKET){ printf("socket hatasi\n"); return 1; }
    int yes = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof yes);

    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if(bind(ls, (struct sockaddr*)&a, sizeof a) != 0){
        printf("Port %d kullanimda. Baska bir Toanest sunucusu acik olabilir.\n", PORT);
        return 1;
    }
    listen(ls, 8);

    printf("Toanest Studio hazir: http://127.0.0.1:%d\n", PORT);
    printf("Klasor : %s\n", g_work);

    settings_load();
    if(!g_outdir[0]){
        char d[1024];
        DWORD n = GetEnvironmentVariableA("USERPROFILE", d, (DWORD)sizeof d);
        if(n > 0 && n < sizeof d) snprintf(g_outdir, sizeof g_outdir, "%s\\Documents\\Toanest", d);
        else snprintf(g_outdir, sizeof g_outdir, "%s\\cikti", g_work);
        make_dirs(g_outdir);
        settings_save();
    } else {
        make_dirs(g_outdir);
    }
    printf("Cikti  : %s\n", g_outdir);
    printf("ffmpeg : %s | yt-dlp : %s\n", g_have_ffmpeg ? "var" : "yok", g_have_ytdlp ? "var" : "yok");
    printf("Kapatmak icin bu pencereyi kapatin.\n");
    fflush(stdout);

    ShellExecuteA(NULL, "open", "http://127.0.0.1:8765", NULL, NULL, SW_SHOWNORMAL);

    for(;;){
        SOCKET c = accept(ls, NULL, NULL);
        if(c == INVALID_SOCKET) continue;
        handle(c);
        closesocket(c);
    }
    return 0;
}
