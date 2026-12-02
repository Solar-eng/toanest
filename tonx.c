/* TONX v0.2 - sarki -> gitar tonu analizi -> Line 6 Helix (.hlx) preset
 * Saf C (C99), harici bagimlilik yok.
 * Derle: gcc -O2 -o tonx.exe tonx.c -lm
 *
 * Kullanim:
 *   tonx <sarki.wav> [-o cikti.hlx] [-n "Preset Adi"] [-dev hxstomp|hxstomp_xl|helix|helix_lt|native]
 *                    [-ir] [-wav gitar_izi.wav] [-sheet rapor.txt] [-csv] [-v]
 *
 * v0.1'den farklari:
 *   - gitar izolasyonu: yan (L-R) sinyal + gitara benzeyen cercevelerin secimi.
 *     Tum mix'in ortalamasi yerine sarkinin "gitar gibi" saniyeleri analiz edilir.
 *   - spektral zarftan amp EQ geri cikarimi (bass/mid/treble/presence).
 *   - sertlik skoru 0..1 ve iki profil arasi agirlikli gecis (blend).
 *   - hedef cihaz: dogru device id, yol/snapshot sayisi (HX Stomp, Stomp XL, Helix, LT, Native).
 *   - gitar izi WAV, musteri raporu ve CSV cikisi.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <time.h>
#include <ctype.h>
#include <direct.h>
#include <sys/stat.h>
#include <windows.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define TONX_VER "0.5"

/* ------------------------------------------------------------------ */
/* WAV okuyucu / yazici (16/24/32-bit PCM + 32-bit float)              */
/* ------------------------------------------------------------------ */
typedef struct { float *data; int n; int sr; int ch; } Audio;

static uint32_t rd32(const unsigned char *p){ return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24); }
static uint16_t rd16(const unsigned char *p){ return (uint16_t)(p[0]|(p[1]<<8)); }
static void wr32(unsigned char *p, uint32_t v){ p[0]=(unsigned char)(v&0xFF); p[1]=(unsigned char)((v>>8)&0xFF); p[2]=(unsigned char)((v>>16)&0xFF); p[3]=(unsigned char)((v>>24)&0xFF); }
static void wr16(unsigned char *p, uint16_t v){ p[0]=(unsigned char)(v&0xFF); p[1]=(unsigned char)((v>>8)&0xFF); }

/* Stereo tutulursa kanallar ayri tutulur (mid/side ayirimi icin gerekli). */
static Audio *wav_load(const char *path, int keepStereo){
    FILE *f = fopen(path, "rb");
    if(!f){ fprintf(stderr, "HATA: dosya acilamadi: %s\n", path); return NULL; }
    fseek(f,0,SEEK_END); long sz = ftell(f); fseek(f,0,SEEK_SET);
    if(sz < 44){ fclose(f); return NULL; }
    unsigned char *buf = malloc((size_t)sz);
    if(!buf){ fclose(f); return NULL; }
    if(fread(buf,1,(size_t)sz,f)!=(size_t)sz){ fclose(f); free(buf); return NULL; }
    fclose(f);
    if(memcmp(buf,"RIFF",4)||memcmp(buf+8,"WAVE",4)){ fprintf(stderr,"HATA: WAV degil\n"); free(buf); return NULL; }
    int fmt = 0, channels = 1, bits = 16, sr = 44100;
    long pos = 12; unsigned char *samples = NULL; long samplesBytes = 0;
    while(pos + 8 <= sz){
        char id[5] = {0}; memcpy(id, buf+pos, 4);
        uint32_t len = rd32(buf+pos+4);
        unsigned char *body = buf+pos+8;
        if(pos + 8 + (long)len > sz) len = (uint32_t)(sz - pos - 8);
        if(!memcmp(id,"fmt ",4)){
            fmt = rd16(body); channels = rd16(body+2); sr = (int)rd32(body+4); bits = rd16(body+14);
        } else if(!memcmp(id,"data",4)){
            samples = body; samplesBytes = (long)len;
        }
        pos += 8 + (long)len + (len & 1);
    }
    if(!samples || channels < 1 || bits < 8){ free(buf); fprintf(stderr,"HATA: gecersiz WAV\n"); return NULL; }
    int bytesPer = bits/8;
    long frames = samplesBytes / (bytesPer*channels);
    int outCh = (keepStereo && channels > 1) ? 2 : 1;
    float *out = malloc(sizeof(float)*(size_t)frames*(size_t)outCh);
    if(!out){ free(buf); return NULL; }
    for(long i=0;i<frames;i++){
        double acc = 0;
        for(int c=0;c<channels;c++){
            const unsigned char *p = samples + (i*channels + c)*bytesPer;
            double v = 0;
            if(fmt == 3 && bits == 32){ float fv; memcpy(&fv,p,4); v = fv; }
            else if(bits == 16){ v = (int16_t)rd16(p) / 32768.0; }
            else if(bits == 24){ int32_t s = (int32_t)((uint32_t)p[0]<<8 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<24) >> 8; v = s / 8388608.0; }
            else if(bits == 32){ v = (int32_t)rd32(p) / 2147483648.0; }
            else if(bits == 8){ v = (p[0]-128)/128.0; }
            acc += v;
            if(outCh==2 && c<2) out[i*2+c] = (float)v;
        }
        if(outCh==1) out[i] = (float)(acc/channels);
    }
    free(buf);
    Audio *a = malloc(sizeof(Audio));
    a->data = out; a->n = (int)frames; a->sr = sr; a->ch = outCh;
    return a;
}

static int wav_write16(const char *path, const float *mono, int n, int sr){
    FILE *f = fopen(path,"wb");
    if(!f){ fprintf(stderr,"HATA: yazilamadi: %s\n", path); return 0; }
    unsigned char h[44];
    memcpy(h,"RIFF",4); wr32(h+4, (uint32_t)(36 + (uint32_t)n*2)); memcpy(h+8,"WAVE",4);
    memcpy(h+12,"fmt ",4); wr32(h+16,16); wr16(h+20,1); wr16(h+22,1);
    wr32(h+24,(uint32_t)sr); wr32(h+28,(uint32_t)(sr*2)); wr16(h+32,2); wr16(h+34,16);
    memcpy(h+36,"data",4); wr32(h+40,(uint32_t)((uint32_t)n*2));
    fwrite(h,1,44,f);
    for(int i=0;i<n;i++){
        double v = mono[i];
        if(v>1) v=1;
        if(v<-1) v=-1;
        int s = (int)lrint(v*32000.0);
        unsigned char b[2]; wr16(b,(uint16_t)(int16_t)s); fwrite(b,1,2,f);
    }
    fclose(f);
    return 1;
}

/* ------------------------------------------------------------------ */
/* FFT (yinelemeli radix-2)                                            */
/* ------------------------------------------------------------------ */
static void fft(double *re, double *im, int n){
    for(int i=1,j=0;i<n;i++){
        int bit = n>>1;
        for(; j & bit; bit>>=1) j ^= bit;
        j ^= bit;
        if(i < j){ double t=re[i]; re[i]=re[j]; re[j]=t; t=im[i]; im[i]=im[j]; im[j]=t; }
    }
    for(int len=2; len<=n; len<<=1){
        double ang = -2.0*M_PI/len, wr = cos(ang), wi = sin(ang);
        for(int i=0;i<n;i+=len){
            double cr = 1, ci = 0;
            for(int j=0;j<len/2;j++){
                double ur = re[i+j], ui = im[i+j];
                double vr = re[i+j+len/2]*cr - im[i+j+len/2]*ci;
                double vi = re[i+j+len/2]*ci + im[i+j+len/2]*cr;
                re[i+j] = ur+vr; im[i+j] = ui+vi;
                re[i+j+len/2] = ur-vr; im[i+j+len/2] = ui-vi;
                double ncr = cr*wr - ci*wi; ci = cr*wi + ci*wr; cr = ncr;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Spektral analiz                                                      */
/* ------------------------------------------------------------------ */
#define NBANDS 6
#define FFTN 4096
static const double BAND_F[NBANDS] = { 80, 160, 320, 800, 2000, 5000 }; /* Hz merkezleri */
static const char  *BAND_N[NBANDS] = { "low", "lowmid", "mid", "himid", "presence", "air" };

typedef struct {
    double band[NBANDS];    /* dB, secilen cercevelerin ortalamasi */
    double tilt;
    double centroid;
    double flatness;
    double zcr;
    double crest;
    double rms;             /* dBFS */
    double lowRatio;
    double f0;              /* en guclu temel adayi (Hz) */
    double harmRatio;
    double guitarShare;     /* 150-1200 Hz (gitar bandi) enerji payi */
    double polyRatio;       /* cercevenin "cok sesli/karmasik" orani 0..1 */
    double periodicity;     /* 0..1 - tek notali, kararli perde */
    double gtrLike;         /* 0..1 - cercevenin gitara benzeme skoru */
    double confidence;      /* 0..1 - ton tespitinin guveni */
    int    frames;          /* analiz edilen cerceve sayisi */
    int    totalFrames;     /* toplam cerceve */
    long   samples;         /* girdi ornek sayisi (mono) */
    double secAnalyzed;
    int    usedSide;        /* yan kanal kullanildi mi */
    /* --- dis referanslar (--ref, YT/internet arastirmasi) --- */
    int    refFound;        /* bu ton icin dis referans bulundu mu */
    double refGain;         /* 0..1 - topluluk referanslarindan tahmini gain */
    double refConf;         /* 0..1 - referanslarin uyumu/guveni */
    int    refCount;        /* kac referans kullanildi */
    double mixConf;         /* 0..1 - ses analizinin kendi guveni (referanssiz) */
} Features;

static int cmp_d(const void *a, const void *b){
    double x = *(const double*)a, y = *(const double*)b;
    return (x<y)?-1:((x>y)?1:0);
}

static int analyze(const char *path, Features *ft, int verbose, float **stemOut, int *stemN){
    Audio *a = wav_load(path, 1);
    if(!a) return 0;
    int N = FFTN;
    if(a->n < N){ fprintf(stderr,"HATA: ses cok kisa\n"); return 0; }
    int sr = a->sr;
    ft->samples = a->n;

    /* mid/side: vokal ortada, gitarlar genelde yanlarda. Yan sinyal enerjisi
     * anlamliysa analiz icin onu kullan (vokal/davul buyuk olcude elenir). */
    float *mono = malloc(sizeof(float)*(size_t)a->n);
    if(!mono){ return 0; }
    double sideE = 0, midE = 0;
    if(a->ch == 2){
        for(int i=0;i<a->n;i++){
            double L = a->data[i*2], R = a->data[i*2+1];
            double M = 0.5*(L+R), S = 0.5*(L-R);
            mono[i] = (float)S;
            sideE += S*S; midE += M*M;
        }
    } else {
        for(int i=0;i<a->n;i++) mono[i] = a->data[i];
        sideE = 1; midE = 0;
    }
    int useSide = (a->ch==2) && (sideE > 0.02 * (midE + 1e-12));
    if(!useSide && a->ch==2)
        for(int i=0;i<a->n;i++) mono[i] = 0.5f*(a->data[i*2]+a->data[i*2+1]);
    ft->usedSide = useSide;
    free(a->data);

    double *win = malloc(sizeof(double)*N);
    for(int i=0;i<N;i++) win[i] = 0.5 - 0.5*cos(2*M_PI*i/(N-1));
    double *re = malloc(sizeof(double)*N), *im = malloc(sizeof(double)*N);

    int hop = N/2;
    int totalFrames = (a->n - N)/hop + 1;
    if(totalFrames < 1){ fprintf(stderr,"HATA: ses cok kisa\n"); return 0; }
    double *score   = calloc((size_t)totalFrames, sizeof(double));
    double *frameDb = calloc((size_t)totalFrames, sizeof(double));
    double *centOf  = calloc((size_t)totalFrames, sizeof(double));
    double *harmOf  = calloc((size_t)totalFrames, sizeof(double));
    double *perOf   = calloc((size_t)totalFrames, sizeof(double));
    double *bandOf  = calloc((size_t)totalFrames*NBANDS, sizeof(double));
    double df = (double)sr / N;

    /* 1. gecis: her cerceve icin skor */
    for(int fi=0; fi<totalFrames; fi++){
        int off = fi*hop;
        double sq = 0;
        for(int i=0;i<N;i++){ double v = mono[off+i]*win[i]; sq += v*v; }
        double db = 10*log10(sq/N + 1e-14);
        frameDb[fi] = db;
        if(db < -70) continue;
        for(int i=0;i<N;i++){ re[i] = mono[off+i]*win[i]; im[i] = 0; }
        fft(re, im, N);

        double bandE[NBANDS], total=0;
        for(int b=0;b<NBANDS;b++){
            double lo = BAND_F[b]/1.6, hi = BAND_F[b]*1.6, e=0; int cnt=0;
            for(int k=1;k<=N/2;k++){ double f=k*df; if(f>=lo && f<hi){ e+=re[k]*re[k]+im[k]*im[k]; cnt++; } }
            bandE[b] = cnt? e/cnt : 1e-12;
            total += bandE[b];
        }
        for(int b=0;b<NBANDS;b++) bandOf[fi*NBANDS+b] = 10*log10(bandE[b]/total + 1e-12);

        double sumF=0,sumP=0;
        for(int k=1;k<=N/2;k++){ double p=re[k]*re[k]+im[k]*im[k]; sumF += k*df*p; sumP += p; }
        double cent = sumP>0 ? sumF/sumP : 0;
        centOf[fi] = cent;

        int kbest=1; double pbest=0;
        for(int k=1;k<=N/2;k++){ double f=k*df; if(f<70||f>1200) continue; double p=re[k]*re[k]+im[k]*im[k]; if(p>pbest){pbest=p;kbest=k;} }
        double f0 = kbest*df, hp=0, tot=0;
        for(int k=1;k<=N/2;k++){
            double f=k*df, p=re[k]*re[k]+im[k]*im[k]; tot += p;
            for(int h=1;h<=10;h++){
                double hf=f0*h; if(hf>N/2*df) break;
                if(fabs(f-hf) <= df*2.5){ hp += p; break; }
            }
        }
        double harm = tot>0 ? hp/tot : 0;
        harmOf[fi] = harm;

        double gE=0, allE=0;
        for(int k=1;k<=N/2;k++){ double f=k*df, p=re[k]*re[k]+im[k]*im[k]; allE+=p; if(f>=150 && f<=1200) gE+=p; }
        double gShare = allE>0 ? gE/allE : 0;

        /* periyodiklik: f0 adayinin ustundeki tepelerin enerji payi.
         * Tek gitar notasi ~0.4-0.8, gurultu/konusma/ritim ~0.05-0.2. */
        double peakE=0, specE=0;
        for(int k=2;k<=N/2;k++){
            double p=re[k]*re[k]+im[k]*im[k];
            specE += p;
            if(p > re[k-1]*re[k-1]+im[k-1]*im[k-1] && p > re[k+1]*re[k+1]+im[k+1]*im[k+1] && p > pbest*0.02)
                peakE += p;
        }
        double per = specE>0 ? peakE/specE : 0;
        perOf[fi] = per;

        double s = 2.0*gShare + 1.5*harm;
        if(cent>250 && cent<2000) s += 0.6;
        else if(cent>150 && cent<3000) s += 0.2;
        s += 1.2*per;                       /* perde/nota netligi */
        if(per < 0.08) s -= 1.0;            /* gurultu / vurus / konusma */
        score[fi] = s;
    }

    /* atak: cerceve enerjisi kendi 1 saniyelik ortalamasinin uzerindeyse bonus */
    int look = (int)(sr/hop); if(look<1) look=1;
    for(int fi=0; fi<totalFrames; fi++){
        if(frameDb[fi] < -70) continue;
        double acc=0; int cnt=0;
        for(int j=fi-look;j<=fi;j++) if(j>=0 && j<totalFrames && frameDb[j]>-70){ acc+=frameDb[j]; cnt++; }
        if(cnt){ double rise = frameDb[fi] - acc/cnt; if(rise>0) score[fi] += 0.02*rise; }
    }

    /* en iyi %25'i sec */
    double *sorted = malloc(sizeof(double)*(size_t)totalFrames);
    memcpy(sorted, score, sizeof(double)*(size_t)totalFrames);
    qsort(sorted,(size_t)totalFrames,sizeof(double),cmp_d);
    double thr = sorted[(int)(totalFrames*0.75)];
    free(sorted);

    char *sel = calloc((size_t)totalFrames, 1);
    double bandSum[NBANDS] = {0}, centSum=0, harmSum=0, gShareSum=0, perSum=0;
    int used = 0;
    for(int fi=0; fi<totalFrames; fi++)
        if(score[fi] >= thr && frameDb[fi] > -70){ sel[fi] = 1; used++; }
    if(used == 0){ fprintf(stderr,"HATA: sessiz kayit\n"); return 0; }

    /* 2. gecis: secilen cercevelerin spektrumu + gitar izi */
    double *powSum = calloc(N/2+1, sizeof(double));
    float *st = stemOut ? calloc((size_t)a->n, sizeof(float)) : NULL;
    for(int fi=0; fi<totalFrames; fi++){
        if(!sel[fi]) continue;
        int off = fi*hop;
        for(int i=0;i<N;i++){ re[i] = mono[off+i]*win[i]; im[i] = 0; }
        fft(re, im, N);
        for(int k=0;k<=N/2;k++) powSum[k] += re[k]*re[k] + im[k]*im[k];
        for(int b=0;b<NBANDS;b++) bandSum[b] += bandOf[fi*NBANDS+b];
        centSum += centOf[fi]; harmSum += harmOf[fi]; perSum += perOf[fi];
        double gE=0,allE=0;
        for(int k=1;k<=N/2;k++){ double f=k*df, p=re[k]*re[k]+im[k]*im[k]; allE+=p; if(f>=150&&f<=1200) gE+=p; }
        gShareSum += allE>0 ? gE/allE : 0;
        if(st) for(int i=0;i<N;i++) st[off+i] += (float)(mono[off+i]*win[i]);
    }
    if(st){
        /* iki gecisli (hop = N/2) Hann toplami sabittir = 1.0 */
        *stemOut = st; *stemN = a->n;
    }

    for(int b=0;b<NBANDS;b++) ft->band[b] = bandSum[b]/used;
    for(int k=0;k<=N/2;k++) powSum[k] /= used;
    ft->centroid = centSum/used;
    ft->harmRatio = harmSum/used;
    ft->guitarShare = gShareSum/used;
    ft->periodicity = perSum/used;
    ft->frames = used;
    ft->totalFrames = totalFrames;
    ft->secAnalyzed = (double)used*hop/sr;
    ft->tilt = ft->band[NBANDS-1] - ft->band[0];

    /* duzluk (80-8000 Hz, ortalamanin -60 dB ustundeki binler) */
    {
        double vals[FFTN/2]; int nv=0;
        for(int k=1;k<=N/2;k++){ double f=k*df; if(f<80||f>8000) continue; vals[nv++]=powSum[k]; }
        double mean=0; for(int i=0;i<nv;i++) mean+=vals[i]; mean/=nv;
        double t = mean*1e-3, sumLog=0,sumLin=0; int cnt=0;
        for(int i=0;i<nv;i++) if(vals[i]>t){ sumLog+=log(vals[i]); sumLin+=vals[i]; cnt++; }
        ft->flatness = cnt ? exp(sumLog/cnt)/(sumLin/cnt) : 0;
    }

    /* zaman alani: secilen cerceveler uzerinden zcr, crest, rms */
    {
        long zc=0; double peak=0, sq=0; long nsamp=0;
        for(int fi=0; fi<totalFrames; fi++){
            if(!sel[fi]) continue;
            int off = fi*hop;
            for(int i=1;i<N;i++){
                if((mono[off+i-1]<0)!=(mono[off+i]<0)) zc++;
                double av = fabs(mono[off+i]); if(av>peak) peak=av;
                sq += (double)mono[off+i]*mono[off+i];
                nsamp++;
            }
        }
        if(nsamp==0) nsamp=1;
        ft->zcr = (double)zc/(double)nsamp;
        double r = sqrt(sq/nsamp);
        ft->crest = r>0 ? peak/r : 0;
        ft->rms = 20*log10(r + 1e-9);
    }

    /* bas enerji orani */
    {
        double lowE=0, allE=0;
        for(int k=1;k<=N/2;k++){ double f=k*df; allE+=powSum[k]; if(f<160) lowE+=powSum[k]; }
        ft->lowRatio = allE>0 ? lowE/allE : 0;
    }

    /* temel frekans */
    {
        int kbest=1; double pbest=0;
        for(int k=1;k<=N/2;k++){ double f=k*df; if(f<70||f>1200) continue; if(powSum[k]>pbest){pbest=powSum[k];kbest=k;} }
        ft->f0 = kbest*df;
    }

    if(verbose)
        fprintf(stderr,"  [analiz] %d/%d cerceve secildi (%.1f sn), yan kanal: %s\n",
                used, totalFrames, ft->secAnalyzed, useSide?"evet":"hayir");

    free(win); free(re); free(im); free(score); free(frameDb);
    free(centOf); free(harmOf); free(perOf); free(bandOf); free(sel); free(powSum); free(mono); free(a);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Hedef cihazlar                                                       */
/* ------------------------------------------------------------------ */
typedef struct {
    const char *key;
    const char *label;
    int deviceId;
    int paths;        /* DSP yolu sayisi */
    int snapshots;
    int maxBlocks;
} Device;

static const Device DEVICES[] = {
    { "hxstomp",    "HX Stomp",           2162694, 1, 3, 8 },
    { "hxstomp_xl", "HX Stomp XL",        2162699, 1, 4, 8 },
    { "helix",      "Helix Floor / Rack", 2162689, 2, 8, 16 },
    { "helix_lt",   "Helix LT",           2162692, 2, 8, 16 },
    { "native",     "Helix Native",       2162944, 2, 8, 16 },
};
#define NDEV ((int)(sizeof(DEVICES)/sizeof(DEVICES[0])))

/* ------------------------------------------------------------------ */
/* Ton profilleri                                                       */
/* ------------------------------------------------------------------ */
typedef struct {
    const char *id;
    const char *label;
    const char *amp;
    const char *cab;
    const char *cabIR;
    const char *drive;
    double gain;
    double bass, mid, treble, presence;
    double driveAmt;
} ToneProfile;

/* Helix model katalogu: line6.com model listesi (681 model).
 * Sadece HX Edit'in tanidigi model adlari buradadir; listede olmayan
 * bir model yazilirsa cihaz "unrecognized models" hatasi verir. */
typedef struct { const char *id; const char *name; } HxModel;
static const HxModel HX_MODELS[] = {
  {"HD2_AmpGermanMahadeva","German Mahadeva"},
  {"HD2_AmpInterstateZed","Interstate Zed"},
  {"HD2_AmpTweedBluesBrt","Tweed Blues Brt"},
  {"HD2_AmpTweedBluesNrm","Tweed Blues Nrm"},
  {"HD2_AmpUSSmallTweed","US Small Tweed"},
  {"HD2_AmpUSDeluxeNrm","US Deluxe Nrm"},
  {"HD2_AmpUSDeluxeVib","US Deluxe Vib"},
  {"HD2_AmpUSDoubleNrm","US Double Nrm"},
  {"HD2_AmpUSDoubleVib","US Double Vib"},
  {"HD2_AmpStoneAge185","Stone Age 185"},
  {"HD2_AmpWhoWatt100","WhoWatt 100"},
  {"HD2_AmpLine6Doom","Line 6 Doom"},
  {"HD2_AmpLine6Epic","Line 6 Epic"},
  {"HD2_AmpBrit2204","Brit 2204"},
  {"HD2_AmpBritJ45Brt","Brit J45 Brt"},
  {"HD2_AmpBritJ45Nrm","Brit J45 Nrm"},
  {"HD2_AmpBritPlexiBrt","Brit Plexi Brt"},
  {"HD2_AmpBritPlexiNrm","Brit Plexi Nrm"},
  {"HD2_AmpBritPlexiJump","Brit Plexi Jump"},
  {"HD2_AmpCaliRectifire","Cali Rectifire"},
  {"HD2_AmpBritP75Brt","Brit P75 Brt"},
  {"HD2_AmpBritP75Nrm","Brit P75 Nrm"},
  {"HD2_AmpMailOrderTwin","Mail Order Twin"},
  {"HD2_AmpSoloLeadClean","Solo Lead Clean"},
  {"HD2_AmpSoloLeadCrunch","Solo Lead Crunch"},
  {"HD2_AmpSoloLeadOD","Solo Lead OD"},
  {"HD2_AmpANGLMeteor","ANGL Meteor"},
  {"HD2_AmpPVPanama","PV Panama"},
  {"HD2_AmpMandarin80","Mandarin 80"},
  {"HD2_AmpGermanUbersonic","German Ubersonic"},
  {"HD2_AmpLine6Elektrik","Line 6 Elektrik"},
  {"HD2_AmpJazzRivet120","Jazz Rivet 120"},
  {"HD2_AmpA30FawnBrt","A30 Fawn Brt"},
  {"HD2_AmpA30FawnNrm","A30 Fawn Nrm"},
  {"HD2_AmpEssexA30","Essex A30"},
  {"HD2_AmpSVBeastBrt","Ampeg SVT Brt"},
  {"HD2_AmpSVBeastNrm","Ampeg SVT Nrm"},
  {"HD2_AmpCali400Ch1","Cali 400 Ch1"},
  {"HD2_AmpCali400Ch2","Cali 400 Ch2"},
  {"HD2_AmpCaliBass","Cali Bass"},
  {"HD2_AmpTucknGo","Ampeg B-15NF"},
  {"HD2_AmpGCougar800","G Cougar 800"},
  {"HD2_AmpDividedDuo","Divided Duo"},
  {"HD2_AmpSoupPro","Soup Pro"},
  {"HD2_AmpEssexA15","Essex A15"},
  {"HD2_AmpMatchstickCh1","Matchstick Ch1"},
  {"HD2_AmpMatchstickCh2","Matchstick Ch2"},
  {"HD2_AmpMatchstickJump","Matchstick Jump"},
  {"HD2_AmpCaliIVLead","Cali IV Lead"},
  {"HD2_AmpCaliIVR1","Cali IV Rhythm 1"},
  {"HD2_AmpCaliIVR2","Cali IV Rhythm 2"},
  {"HD2_AmpLine62204Mod","Line 6 2204 Mod"},
  {"HD2_AmpLine6Fatality","Line 6 Fatality"},
  {"HD2_AmpArchetypeClean","Archetype Clean"},
  {"HD2_AmpArchetypeLead","Archetype Lead"},
  {"HD2_AmpLine6Litigator","Line 6 Litigator"},
  {"HD2_AmpBusyOneCh1","Busy One Ch1"},
  {"HD2_AmpBusyOneCh2","Busy One Ch2"},
  {"HD2_AmpBusyOneJump","Busy One Jump"},
  {"HD2_AmpDelSol300","Del Sol 300"},
  {"HD2_AmpLine6Badonk","Line 6 Badonk"},
  {"HD2_AmpWoodyBlue","Woody Blue"},
  {"HD2_AmpAgua51","Agua 51"},
  {"HD2_AmpBritTremBrt","Brit Trem Brt"},
  {"HD2_AmpBritTremJump","Brit Trem Jump"},
  {"HD2_AmpBritTremNrm","Brit Trem Nrm"},
  {"HD2_AmpCartographer","Cartographer"},
  {"HD2_AmpDerailedIngrid","Derailed Ingrid"},
  {"HD2_AmpVoltageQueen","Voltage Queen"},
  {"HD2_AmpPlacaterDirty","Placater Dirty"},
  {"HD2_AmpCaliTexasCh2","Cali Texas Ch 2"},
  {"HD2_AmpCaliTexasCh1","Cali Texas Ch 1"},
  {"HD2_AmpPlacaterClean","Placater Clean"},
  {"HD2_AmpSVT4Pro","SVT-4 Pro"},
  {"HD2_AmpGrammaticoBrt","GrammaticoLG Brt"},
  {"HD2_AmpGrammaticoJump","GrammaticoLG Jump"},
  {"HD2_AmpGrammaticoNrm","GrammaticoLG Nrm"},
  {"HD2_AmpFullertonBrt","Fullerton Brt"},
  {"HD2_AmpFullertonJump","Fullerton Jump"},
  {"HD2_AmpFullertonNrm","Fullerton Nrm"},
  {"HD2_AmpRevvGenRed","Revv Gen Red"},
  {"HD2_AmpRevvGenPurple","Revv Gen Purple"},
  {"HD2_AmpUSPrincess","US Princess"},
  {"HD2_AmpDasBenzinLead","Das Benzin Lead"},
  {"HD2_AmpDasBenzinMega","Das Benzin Mega"},
  {"HD2_AmpMandarinRocker","Mandarin Rocker"},
  {"HD2_AmpLine6Ventoux","Line 6 Ventoux"},
  {"HD2_AmpMoonNrm","Moo)))n Nrm"},
  {"HD2_AmpMoonBrt","Moo)))n Brt"},
  {"HD2_AmpMoonJump","Moo)))n Jump"},
  {"HD2_AmpLine6Oblivion","Line 6 Oblivion"},
  {"HD2_AmpLine6Kinetic","Line 6 Kinectic"},
  {"HD2_AmpLine6Voltage","Line 6 Voltage"},
  {"HD2_AmpLine6Clarity","Line 6 Clarity"},
  {"HD2_AmpLine6Aristocrat","Line 6 Aristocrat"},
  {"HD2_AmpLine6Carillon","Line 6 Carillon"},
  {"HD2_AmpPVVitriolCrunch","PV VitriolCrunch"},
  {"HD2_AmpPVVitriolLead","PV Vitriol Lead"},
  {"HD2_AmpAguaSledge","Agua Sledge"},
  {"HD2_AmpLine6Elmsley","Line 6 Elmsley"},
  {"HD2_AmpGSG100","Grammatico GSG"},
  {"HD2_AmpUSDripmanNorm","US Dripman Norm"},
  {"HD2_AmpBrit2203","Brit 2203"},
  {"HD2_AmpMandarinBass200","Mandarin Bass200"},
  {"HD2_AmpPVVitriolClean","PV Vitriol Clean"},
  {"HD2_AmpUSSuperNorm","US Super Nrm"},
  {"HD2_AmpUSSuperVib","US Super Vib"},
  {"HD2_AmpGermanXtraBlue","German Xtra Blue"},
  {"HD2_AmpGermanXtraRed","German Xtra Red"},
  {"HD2_AmpEVPanamaRed","EV Panama Red"},
  {"HD2_AmpEVPanamaBlue","EV Panama Blue"},
  {"HD2_AppDSPFlow1Input","Input"},
  {"HD2_AppDSPFlow2Input","Input"},
  {"HD2_AppDSPFlowOutput","Output"},
  {"HD2_AppDSPFlowSplitAB","Split A/B"},
  {"HD2_AppDSPFlowSplitXOver","Split Crossover"},
  {"HD2_AppDSPFlowSplitY","Split Y"},
  {"HD2_AppDSPFlowJoin","Mixer"},
  {"HelixPlugin_AppDSPFlow1Input","Input"},
  {"HelixPlugin_AppDSPFlowOutput","Output"},
  {"HelixFx_AppDSPFlowInput","Input"},
  {"HelixFx_AppDSPFlowOutput","Output"},
  {"HelixStomp_AppDSPFlowInput","Input"},
  {"HelixStomp_AppDSPFlowOutputMain","Output"},
  {"HelixStomp_AppDSPFlowOutputSend","Output"},
  {"HD2_AppDSPFlowSplitDyn","Split Dynamic"},
  {"HD2_Cab1x6x9SoupProEllipse","Soup Pro Ellipse"},
  {"HD2_Cab1x8SmallTweed","1x8 Small Tweed"},
  {"HD2_Cab1x12Lead80","1x12 Lead 80"},
  {"HD2_Cab1x12Celest12H","1x12 Celest 12H"},
  {"HD2_Cab1x12USDeluxe","1x12 US Deluxe"},
  {"HD2_Cab1x12FieldCoil","1x12 Field Coil"},
  {"HD2_Cab1x12BlueBell","1x12 Blue Bell"},
  {"HD2_Cab1x15TucknGo","1x15 Ampeg B-15"},
  {"HD2_Cab2x12Interstate","2x12 Interstate"},
  {"HD2_Cab2x12JazzRivet","2x12 Jazz Rivet"},
  {"HD2_Cab2x12MailC12Q","2x12 Mail C12Q"},
  {"HD2_Cab2x12DoubleC12N","2x12 Double C12N"},
  {"HD2_Cab2x12BlueBell","2x12 Blue Bell"},
  {"HD2_Cab2x12SilverBell","2x12 Silver Bell"},
  {"HD2_Cab2x15Brute","2x15 Brute"},
  {"HD2_Cab4x10Rhino","4x10 Ampeg HLF"},
  {"HD2_Cab4x10TweedP10R","4x10 Tweed P10R"},
  {"HD2_Cab4x12UberT75","4x12 Uber T75"},
  {"HD2_Cab4x12UberV30","4x12 Uber V30"},
  {"HD2_Cab4x12XXLV30","4x12 XXL V30"},
  {"HD2_Cab4x12WhoWatt100","4x12 WhoWatt 100"},
  {"HD2_Cab4x121960T75","4x12 1960 T75"},
  {"HD2_Cab4x12Greenback20","4x12 Greenback 20"},
  {"HD2_Cab4x12Greenback25","4x12 Greenback 25"},
  {"HD2_Cab4X12CaliV30","4x12 Cali V30"},
  {"HD2_Cab4x12MandarinEM","4x12 Mandarin EM"},
  {"HD2_Cab4x12Blackback30","4x12 Blackback 30"},
  {"HD2_Cab4x12SoloLeadEM","4x12 SoloLead EM"},
  {"HD2_Cab6x10CaliPower","6x10 Cali Power"},
  {"HD2_Cab8x10SVBeast","8x10 Ampeg SVT-E"},
  {"HD2_Cab1x12CaliExt","1x12 Cali EXT"},
  {"HD2_Cab1x12CaliIV","1x12 Cali IV"},
  {"HD2_Cab1x12DelSol","1x12 Del Sol"},
  {"HD2_Cab1x12MatchG25","2x12 Match G25"},
  {"HD2_Cab1x12MatchH30","2x12 Match H30"},
  {"HD2_Cab1x18DelSol","1x18 Del Sol"},
  {"HD2_Cab1x18WoodyBlue","1x18 Woody Blue"},
  {"HD2_Cab1x12Fullerton5C3","1x12 Fullerton"},
  {"HD2_Cab1x12Grammatico5E3","1x12 Grammatico"},
  {"HD2_Cab1x10PrincessCopperhead","1x10 US Princess"},
  {"HD2_Cab1x12PrincessBlue","1x12 US Princess"},
  {"HD2_CabMicIr_2x12JazzRivet","2x12 Jazz Rivet"},
  {"HD2_CabMicIr_2x12MailC12Q","2x12 Mail C12Q"},
  {"HD2_CabMicIr_2x12Mandarin","2x12 Mandarin 30"},
  {"HD2_CabMicIr_4x121960AT75","4x12 1960A T75"},
  {"HD2_CabMicIr_4x12BlackbackH30","4x12 Blackback30"},
  {"HD2_CabMicIr_4x12BritV30","4x12 Brit V30"},
  {"HD2_CabMicIr_4x12CaliV30","4x12 Cali V30"},
  {"HD2_CabMicIr_4x12Mandarin","4x12 Mandarin EM"},
  {"HD2_CabMicIr_4x12MOONT75","4x12 MOO)))N T75"},
  {"HD2_CabMicIr_4x12UberT75","4x12 Uber T75"},
  {"HD2_CabMicIr_4x12UberV30","4x12 Uber V30"},
  {"HD2_CabMicIr_4x12XXLV30","4x12 XXL V30"},
  {"HD2_CabMicIr_1x12Grammatico","1x12 Grammatico"},
  {"HD2_CabMicIr_2x12BlueBell","2x12 Blue Bell"},
  {"HD2_CabMicIr_1x12USDeluxe","1x12 US Deluxe"},
  {"HD2_CabMicIr_2x12DoubleC12N","2x12 Double C12N"},
  {"HD2_CabMicIr_4x10TweedP10R","4x10 Tweed P10R"},
  {"HD2_CabMicIr_4x12Greenback25","4x12 Greenback 25"},
  {"HD2_CabMicIr_2x15Brute","2x15 Brute"},
  {"HD2_CabMicIr_8x10SVTAV","8x10 SVT AV"},
  {"HD2_CabMicIr_1x10USPrincess","1x10 US Princess"},
  {"HD2_CabMicIr_1x15AmpegB15","1x15 Ampeg B-15"},
  {"HD2_CabMicIr_4x10Garden","4x10 Garden"},
  {"HD2_CabMicIr_1x12CaliEXT","1x12 Cali EXT"},
  {"HD2_CabMicIr_1x12BlueBell","1x12 Blue Bell"},
  {"HD2_CabMicIr_4x10AmpegPro","4x10 Ampeg Pro"},
  {"HD2_CabMicIr_4x12Greenback20","4x12 Greenback20"},
  {"HD2_CabMicIr_1x12Epicenter","1x12 Epicenter"},
  {"HD2_CabMicIr_2x12SilverBell","2x12 Silver Bell"},
  {"HD2_CabMicIr_2x12MatchH30","2x12 Match H30"},
  {"HD2_CabMicIr_2x12MatchG25","2x12 Match H30"},
  {"HD2_CabMicIr_1x12OpenCast","1x12 Open Cast"},
  {"HD2_CabMicIr_1x12OpenCream","1x12 Open Cream"},
  {"HD2_CabMicIr_4x12Greenback30","4x12 Greenback30"},
  {"HD2_CabMicIr_2x12Interstate","2x12 Interstate"},
  {"HD2_CabMicIr_SoupProEllipse","Soup Pro Ellipse"},
  {"HD2_CabMicIr_1x12Fullerton","1x12 Fullerton"},
  {"HD2_CabMicIr_1x8SmallTweed","1x8 Small Tweed"},
  {"HD2_CabMicIr_1x12CaliIV","1x12 Cali IV"},
  {"HD2_CabMicIr_2x15USDripman","2x15 US Dripman"},
  {"HD2_CabMicIr_6x10CaliPower","6x10 Cali Power"},
  {"HD2_CabMicIr_4x12WhoWatt100","4x12 WhoWatt 100"},
  {"HD2_CabMicIr_4x10USSuper","4x10 US Super"},
  {"HD2_CabMicIr_4x12SoloLeadEM","4x12 SoloLead EM"},
  {"HD2_CabMicIr_4x12CartogGuv","4x12 Cartog Guv"},
  {"HD2_CabMicIr_4x12CartogC90","4x12 Cartog C90"},
  {"HD2_CabMicIr_2x12JazzRivetWithPan","2x12 Jazz Rivet"},
  {"HD2_CabMicIr_2x12MailC12QWithPan","2x12 Mail C12Q"},
  {"HD2_CabMicIr_2x12MandarinWithPan","2x12 Mandarin 30"},
  {"HD2_CabMicIr_4x121960AT75WithPan","4x12 1960A T75"},
  {"HD2_CabMicIr_4x12BlackbackH30WithPan","4x12 Blackback30"},
  {"HD2_CabMicIr_4x12BritV30WithPan","4x12 Brit V30"},
  {"HD2_CabMicIr_4x12CaliV30WithPan","4x12 Cali V30"},
  {"HD2_CabMicIr_4x12MandarinWithPan","4x12 Mandarin EM"},
  {"HD2_CabMicIr_4x12MOONT75WithPan","4x12 MOO)))N T75"},
  {"HD2_CabMicIr_4x12UberT75WithPan","4x12 Uber T75"},
  {"HD2_CabMicIr_4x12UberV30WithPan","4x12 Uber V30"},
  {"HD2_CabMicIr_4x12XXLV30WithPan","4x12 XXL V30"},
  {"HD2_CabMicIr_1x12GrammaticoWithPan","1x12 Grammatico"},
  {"HD2_CabMicIr_2x12BlueBellWithPan","2x12 Blue Bell"},
  {"HD2_CabMicIr_1x12USDeluxeWithPan","1x12 US Deluxe"},
  {"HD2_CabMicIr_2x12DoubleC12NWithPan","2x12 Double C12N"},
  {"HD2_CabMicIr_4x10TweedP10RWithPan","4x10 Tweed P10R"},
  {"HD2_CabMicIr_4x12Greenback25WithPan","4x12 Greenback 25"},
  {"HD2_CabMicIr_2x15BruteWithPan","2x15 Brute"},
  {"HD2_CabMicIr_8x10SVTAVWithPan","8x10 SVT AV"},
  {"HD2_CabMicIr_1x10USPrincessWithPan","1x10 US Princess"},
  {"HD2_CabMicIr_1x15AmpegB15WithPan","1x15 Ampeg B-15"},
  {"HD2_CabMicIr_4x10GardenWithPan","4x10 Garden"},
  {"HD2_CabMicIr_1x12CaliEXTWithPan","1x12 Cali EXT"},
  {"HD2_CabMicIr_1x12BlueBellWithPan","1x12 Blue Bell"},
  {"HD2_CabMicIr_4x10AmpegProWithPan","4x10 Ampeg Pro"},
  {"HD2_CabMicIr_4x12Greenback20WithPan","4x12 Greenback20"},
  {"HD2_CabMicIr_1x12EpicenterWithPan","1x12 Epicenter"},
  {"HD2_CabMicIr_2x12SilverBellWithPan","2x12 Silver Bell"},
  {"HD2_CabMicIr_2x12MatchH30WithPan","2x12 Match H30"},
  {"HD2_CabMicIr_2x12MatchG25WithPan","2x12 Match H30"},
  {"HD2_CabMicIr_1x12OpenCastWithPan","1x12 Open Cast"},
  {"HD2_CabMicIr_1x12OpenCreamWithPan","1x12 Open Cream"},
  {"HD2_CabMicIr_4x12Greenback30WithPan","4x12 Greenback30"},
  {"HD2_CabMicIr_2x12InterstateWithPan","2x12 Interstate"},
  {"HD2_CabMicIr_SoupProEllipseWithPan","Soup Pro Ellipse"},
  {"HD2_CabMicIr_1x12FullertonWithPan","1x12 Fullerton"},
  {"HD2_CabMicIr_1x8SmallTweedWithPan","1x8 Small Tweed"},
  {"HD2_CabMicIr_1x12CaliIVWithPan","1x12 Cali IV"},
  {"HD2_CabMicIr_2x15USDripmanWithPan","2x15 US Dripman"},
  {"HD2_CabMicIr_6x10CaliPowerWithPan","6x10 Cali Power"},
  {"HD2_CabMicIr_4x12WhoWatt100WithPan","4x12 WhoWatt 100"},
  {"HD2_CabMicIr_4x10USSuperWithPan","4x10 US Super"},
  {"HD2_CabMicIr_4x12SoloLeadEMWithPan","4x12 SoloLead EM"},
  {"HD2_CabMicIr_4x12CartogGuvWithPan","4x12 Cartog Guv"},
  {"HD2_CabMicIr_4x12CartogC90WithPan","4x12 Cartog C90"},
  {"HD2_Chorus70sChorus","70s Chorus"},
  {"HD2_ChorusTrinityChorus","Trinity Chorus"},
  {"HD2_Chorus","Chorus"},
  {"HD2_FlangerHarmonicFlanger","Harmonic Flanger"},
  {"HD2_FlangerCourtesanFlange","Courtesan Flange"},
  {"HD2_FlangerGrayFlanger","Gray Flanger"},
  {"HD2_PhaserScriptModPhase","Script Mod Phase"},
  {"HD2_PhaserUbiquitousVibe","Ubiquitous Vibe"},
  {"HD2_RingModulatorPitchRingMod","Pitch Ring Mod"},
  {"HD2_RingModulatorAMRingMod","AM Ring Mod"},
  {"HD2_Rotary122Rotary","122 Rotary"},
  {"HD2_Rotary145Rotary","145 Rotary"},
  {"HD2_RotaryVibeRotary","Vibe Rotary"},
  {"HD2_TremoloOpticalTrem","Optical Trem"},
  {"HD2_Tremolo60sBiasTrem","60s Bias Trem"},
  {"HD2_VibratoBubbleVibrato","Bubble Vibrato"},
  {"HD2_FlangerDynamixFlanger","Dynamix Flanger"},
  {"HD2_PhaserDeluxePhaser","Deluxe Phaser"},
  {"HD2_TremoloTremolo","Tremolo"},
  {"HD2_TremoloHarmonic","Harmonic Tremolo"},
  {"HD2_ChorusPlastiChorus","PlastiChorus"},
  {"HD2_TremoloPattern","Bleat Chop Trem"},
  {"HD2_DelayDoubleDouble","Double Take"},
  {"HD2_MM4PatternTrem","Pattern Trem"},
  {"HD2_MM4Panner","Panner"},
  {"HD2_MM4BiasTremolo","Bias Tremolo"},
  {"HD2_MM4OptoTremolo","Opto Tremolo"},
  {"HD2_MM4ScriptPhase","Script Phase"},
  {"HD2_MM4PannedPhaser","Panned Phaser"},
  {"HD2_MM4DualPhaser","Dual Phaser"},
  {"HD2_MM4UVibe","U-Vibe"},
  {"HD2_MM4Phaser","Phaser"},
  {"HD2_MM4PitchVibrato","Pitch Vibrato"},
  {"HD2_MM4AnalogChorus","Analog Chorus"},
  {"HD2_MM4TriChorus","Tri Chorus"},
  {"HD2_MM4FrequencyShifter","Freq Shift"},
  {"HD2_MM4RotaryDrum","Rotary Drum"},
  {"HD2_MM4RotaryDrumHorn","Rotary Drum/Horn"},
  {"HD2_M1380AFlanger","80A Flanger"},
  {"HD2_M13ACFlanger","AC Flanger"},
  {"HD2_MM4AnalogFlanger","Analog Flanger"},
  {"HD2_MM4BarberpolePhaser","Barberpole Phaser"},
  {"HD2_MM4Dimension","Dimension"},
  {"HD2_MM4JetFlanger","Jet Flanger"},
  {"HD2_MM4RingModulator","Ring Modulator"},
  {"HD2_PhaserPebblePhaser","Pebble Phaser"},
  {"L6SPB_PolyChorus","Poly Detune"},
  {"HD2_RetroReel","Retro Reel"},
  {"TapeEater","Tape Eater"},
  {"Warble_Matic","Warble Eater"},
  {"SampleAndHold","Random S&H"},
  {"Sweeper","Sweeper"},
  {"HD2_ChorusAmpegLiquifier","Ampeg Liquifier"},
  {"VIC_FlexoVibe","FlexoVibe"},
  {"HD2_Chorus4Voice","4-Voice Chorus"},
  {"HD2_Rotary3Rotor","Triple Rotary"},
  {"HD2_CompressorLAStudioComp","LA Studio Comp"},
  {"HD2_CompressorDeluxeComp","Deluxe Comp"},
  {"HD2_CompressorRedSqueeze","Red Squeeze"},
  {"HD2_Compressor3BandComp","3-Band Comp"},
  {"HD2_CompressorAutoSwell","Autoswell"},
  {"HD2_CompressorKinkyComp","Kinky Comp"},
  {"HD2_DM4TubeComp","Tube Comp"},
  {"HD2_DM4RedComp","Red Comp"},
  {"HD2_DM4BlueComp","Blue Comp"},
  {"HD2_DM4BlueCompTreb","Blue Comp Treb"},
  {"HD2_DM4VettaComp","Vetta Comp"},
  {"HD2_DM4VettaJuice","Vetta Juice"},
  {"HD2_DM4BoostComp","Boost Comp"},
  {"HD2_CompressorRochesterComp","Rochester Comp"},
  {"HD2_CompressorTransientShaper","Transient Shaper"},
  {"HD2_GateHorizonGate","Horizon Gate"},
  {"HD2_CompressorOptoComp","Ampeg Opto Comp"},
  {"VIC_FeedbackSim","Feedbacker"},
  {"HD2_PitchPitchWham","Pitch Wham"},
  {"HD2_PitchTwinHarmony","Twin Harmony"},
  {"HD2_SynthSubtractive","3 Osc Synth"},
  {"HD2_PitchDualPitch","Dual Pitch"},
  {"HD2_PitchSimplePitch","Simple Pitch"},
  {"HD2_Synth3NoteGenerator","3 Note Generator"},
  {"HD2_Synth4OSCGenerator","4 OSC Generator"},
  {"HD2_DM4BassOctaver","Bass Octaver"},
  {"HD2_FM4OctiSynth","Octi Synth"},
  {"HD2_FM4SynthOMatic","Synth O Matic"},
  {"HD2_FM4AttackSynth","Attack Synth"},
  {"HD2_FM4SynthString","Synth String"},
  {"HD2_FM4Growler","Growler"},
  {"HD2_M13TwoVoiceHarmony","Smart Harmony"},
  {"L6SPB_PolyPitch","Poly Pitch"},
  {"L6SPB_PolyWham","Poly Wham"},
  {"L6SPB_PolyBassWham","Poly Bass Wham"},
  {"L6SPB_PolyDowntune","Poly Capo"},
  {"L6SPB_12String","12-String"},
  {"VIC_PitchTwelveString","12-String"},
  {"BuzzWave","Buzz Wave"},
  {"RezSynth","Rez Synth"},
  {"SeismicSynth","Seismik Synth"},
  {"SynthAnalog","Analog Synth"},
  {"SynthLead","Synth Lead"},
  {"SynthString","String Theory"},
  {"SynthFX","Synth FX"},
  {"Saturn5RingMod","Saturn 5 RingMod"},
  {"SynthHarmony","Synth Harmony"},
  {"DoubleBass","Double Bass"},
  {"VIC_PitchBoctaver","Boctaver"},
  {"HD2_DelayDuckedDelay","Ducked Delay"},
  {"HD2_DelayAdriaticDelay","Adriatic Delay"},
  {"HD2_DelayBucketBrigade","Bucket Brigade"},
  {"HD2_DelaySimpleDelay","Simple Delay"},
  {"HD2_DelayModChorusEcho","Mod/Chorus Echo"},
  {"HD2_DelayElephantMan","Elephant Man"},
  {"HD2_DelayTransistorTape","Transistor Tape"},
  {"HD2_DelaySweepEcho","Sweep Echo"},
  {"HD2_DelayPingPong","Ping Pong"},
  {"HD2_DelayHarmonyDelay","Harmony Delay"},
  {"HD2_DelayMultitap4","Multitap 4"},
  {"HD2_DelayMultitap6","Multitap 6"},
  {"HD2_DelayReverseDelay","Reverse Delay"},
  {"HD2_DelayDualDelay","Dual Delay"},
  {"HD2_DelayVintageDigital","Vintage Digital"},
  {"HD2_DelayVintageDigitalV2","Vintage Digital"},
  {"HD2_DelayPitch","Pitch Echo"},
  {"HD2_DelaySwellAdriatic","Adriatic Swell"},
  {"HD2_DelaySwellVintageDigital","Vintage Swell"},
  {"HD2_DelayCosmosEcho","Cosmos Echo"},
  {"HD2_DelayMultiPass","Multi Pass"},
  {"HD2_DL4PingPong","Ping Pong"},
  {"HD2_DL4DynamicDelayStereo","Dynamic"},
  {"HD2_DL4StereoDelay","Stereo"},
  {"HD2_DL4DigDelay","Digital"},
  {"HD2_DL4DigDelayWithMod","Digital w/Mod"},
  {"HD2_DL4Reverse","Reverse"},
  {"HD2_DL4LowResDelay","Lo Res"},
  {"HD2_DL4TubeEchoStereo","Tube Echo"},
  {"HD2_DL4SweepEchoStereo","Sweep Echo"},
  {"HD2_DL4AnalogDelayStereo","Analog Echo"},
  {"HD2_DL4AnalogDelayStereoMod","Analog w/Mod"},
  {"HD2_DL4AutoVolStereo","Auto-Vol Echo"},
  {"HD2_DL4MultiheadStereo","Multi-Head"},
  {"HD2_DL4EchoPlatterStereo","Echo Platter"},
  {"HD2_DL4TapeEchoStereo","Tape Echo"},
  {"Victoria_ShufflingDelay","Glitch Delay"},
  {"L6SPB_InfSustain","Poly Sustain"},
  {"Victoria_EuclideanDelay","Euclidean Delay"},
  {"VIC_DelayPolySustain","Poly Sustain"},
  {"VIC_DelayGlitch","Glitch Delay"},
  {"L6BubbleEcho","Bubble Echo"},
  {"L6PhazeEko","Phaze Eko"},
  {"HD2_DelayHeliosphere","Heliosphere"},
  {"HD2_DelayADT","ADT"},
  {"HD2_DelayCrissCross","Crisscross"},
  {"VIC_DelayStutterEdit","Tesselator"},
  {"VIC_DelayRatchet","Ratchet"},
  {"HD2_PreampGermanMahadeva","German Mahadeva"},
  {"HD2_PreampGermanUbersonic","German Ubersonic"},
  {"HD2_PreampInterstateZed","Interstate Zed"},
  {"HD2_PreampTweedBluesBrt","Tweed Blues Brt"},
  {"HD2_PreampTweedBluesNrm","Tweed Blues Nrm"},
  {"HD2_PreampUSSmallTweed","US Small Tweed"},
  {"HD2_PreampUSDeluxeNrm","US Deluxe Nrm"},
  {"HD2_PreampUSDeluxeVib","US Deluxe Vib"},
  {"HD2_PreampUSDoubleNrm","US Double Nrm"},
  {"HD2_PreampUSDoubleVib","US Double Vib"},
  {"HD2_PreampStoneAge185","Stone Age 185"},
  {"HD2_PreampLine6Doom","Line 6 Doom"},
  {"HD2_PreampLine6Epic","Line 6 Epic"},
  {"HD2_PreampBrit2204","Brit 2204"},
  {"HD2_PreampBritJ45Brt","Brit J45 Brt"},
  {"HD2_PreampBritJ45Nrm","Brit J45 Nrm"},
  {"HD2_PreampBritPlexiBrt","Brit Plexi Brt"},
  {"HD2_PreampBritPlexiNrm","Brit Plexi Nrm"},
  {"HD2_PreampBritPlexiJump","Brit Plexi Jump"},
  {"HD2_PreampBritP75Brt","Brit P75 Brt"},
  {"HD2_PreampBritP75Nrm","Brit P75 Nrm"},
  {"HD2_PreampPVPanama","PV Panama"},
  {"HD2_PreampMailOrderTwin","Mail Order Twin"},
  {"HD2_PreampSoloLeadClean","Solo Lead Clean"},
  {"HD2_PreampSoloLeadCrunch","Solo Lead Crunch"},
  {"HD2_PreampSoloLeadOD","Solo Lead OD"},
  {"HD2_PreampEssexA15","Essex A15"},
  {"HD2_PreampMandarin80","Mandarin 80"},
  {"HD2_PreampLine6Elektrik","Line 6 Elektrik"},
  {"HD2_PreampA30FawnBrt","A30 Fawn Brt"},
  {"HD2_PreampA30FawnNrm","A30 Fawn Nrm"},
  {"HD2_PreampEssexA30","Essex A30"},
  {"HD2_PreampSoupPro","Soup Pro"},
  {"HD2_PreampDividedDuo","Divided Duo"},
  {"HD2_PreampTucknGo","Ampeg B-15NF"},
  {"HD2_PreampGCougar800","G Cougar 800"},
  {"HD2_PreampANGLMeteor","ANGL Meteor"},
  {"HD2_PreampSVBeastBrt","Ampeg SVT Brt"},
  {"HD2_PreampSVBeastNrm","Ampeg SVT Nrm"},
  {"HD2_PreampWhoWatt100","WhoWatt 100"},
  {"HD2_PreampCaliRectifire","Cali Rectifire"},
  {"HD2_PreampCali400Ch1","Cali 400 Ch1"},
  {"HD2_PreampCali400Ch2","Cali 400 Ch2"},
  {"HD2_PreampCaliBass","Cali Bass"},
  {"HD2_PreampJazzRivet120","Jazz Rivet 120"},
  {"HD2_PreampVintagePre","Studio Tube Pre"},
  {"HD2_PreampMatchstickCh1","Matchstick Ch1"},
  {"HD2_PreampMatchstickCh2","Matchstick Ch2"},
  {"HD2_PreampMatchstickJump","Matchstick Jump"},
  {"HD2_PreampCaliIVLead","Cali IV Lead"},
  {"HD2_PreampCaliIVR1","Cali IV Rhythm 1"},
  {"HD2_PreampCaliIVR2","Cali IV Rhythm 2"},
  {"HD2_PreampLine6Fatality","Line 6 Fatality"},
  {"HD2_PreampLine62204Mod","Line 6 2204 Mod"},
  {"HD2_PreampLine62204ModV2","Line 6 2204 Mod"},
  {"HD2_PreampArchetypeClean","Archetype Clean"},
  {"HD2_PreampArchetypeLead","Archetype Lead"},
  {"HD2_PreampLine6Litigator","Line 6 Litigator"},
  {"HD2_PreampBusyOneCh1","Busy One Ch1"},
  {"HD2_PreampBusyOneCh2","Busy One Ch2"},
  {"HD2_PreampBusyOneJump","Busy One Jump"},
  {"HD2_PreampDelSol300","Del Sol 300"},
  {"HD2_PreampLine6Badonk","Line 6 Badonk"},
  {"HD2_PreampWoodyBlue","Woody Blue"},
  {"HD2_PreampAgua51","Agua 51"},
  {"HD2_PreampBritTremBrt","Brit Trem Brt"},
  {"HD2_PreampBritTremJump","Brit Trem Jump"},
  {"HD2_PreampBritTremNrm","Brit Trem Nrm"},
  {"HD2_PreampCartographer","Cartographer"},
  {"HD2_PreampDerailedIngrid","Derailed Ingrid"},
  {"HD2_PreampVoltageQueen","Voltage Queen"},
  {"HD2_PreampPlacaterDirty","Placater Dirty"},
  {"HD2_PreampCaliTexasCh2","Cali Texas Ch 2"},
  {"HD2_PreampCaliTexasCh1","Cali Texas Ch 1"},
  {"HD2_PreampPlacaterClean","Placater Clean"},
  {"HD2_PreampSVT4Pro","SVT-4 Pro"},
  {"HD2_PreampGrammaticoBrt","GrammaticoLG Brt"},
  {"HD2_PreampGrammaticoJump","GrammaticoLG Jump"},
  {"HD2_PreampGrammaticoNrm","GrammaticoLG Nrm"},
  {"HD2_PreampFullertonBrt","Fullerton Brt"},
  {"HD2_PreampFullertonJump","Fullerton Jump"},
  {"HD2_PreampFullertonNrm","Fullerton Nrm"},
  {"HD2_PreampRevvGenRed","Revv Gen Red"},
  {"HD2_PreampRevvGenPurple","Revv Gen Purple"},
  {"HD2_PreampUSPrincess","US Princess"},
  {"HD2_PreampDasBenzinLead","Das Benzin Lead"},
  {"HD2_PreampDasBenzinMega","Das Benzin Mega"},
  {"HD2_PreampMandarinRocker","Mandarin Rocker"},
  {"HD2_PreampLine6Ventoux","Line 6 Ventoux"},
  {"HD2_PreampMoonNrm","Moo)))n Nrm"},
  {"HD2_PreampMoonBrt","Moo)))n Brt"},
  {"HD2_PreampMoonJump","Moo)))n Jump"},
  {"HD2_PreampLine6Oblivion","Line 6 Oblivion"},
  {"HD2_PreampLine6Kinetic","Line 6 Kinetic"},
  {"HD2_PreampLine6Voltage","Line 6 Voltage"},
  {"HD2_PreampLine6Clarity","Line 6 Clarity"},
  {"HD2_PreampLine6Aristocrat","Line6 Aristocrat"},
  {"HD2_PreampLine6Carillon","Line 6 Carillon"},
  {"HD2_PreampPVVitriolCrunch","PV VitriolCrunch"},
  {"HD2_PreampPVVitriolLead","PV Vitriol Lead"},
  {"HD2_PreampAguaSledge","Aqua Sledge"},
  {"HD2_PreampLine6Elmsley","Line 6 Elmsley"},
  {"HD2_PreampGSG100","Grammatico GSG"},
  {"HD2_PreampUSDripmanNorm","US Dripman Norm"},
  {"HD2_PreampBrit2203","Brit 2203"},
  {"HD2_PreampMandarinBass200","Mandarin Bass200"},
  {"HD2_PreampPVVitriolClean","PV Vitriol Clean"},
  {"HD2_PreampUSSuperNorm","US Super Nrm"},
  {"HD2_PreampUSSuperVib","US Super Vib"},
  {"HD2_PreampGermanXtraBlue","German Xtra Blue"},
  {"HD2_PreampGermanXtraRed","German Xtra Red"},
  {"HD2_PreampEVPanamaRed","EV Panama Red"},
  {"HD2_PreampEVPanamaBlue","EV Panama Blue"},
  {"HD2_DistTopSecretOD","Top Secret OD"},
  {"HD2_DistHedgehogD9","Hedgehog D9"},
  {"HD2_DistValveDriver","Valve Driver"},
  {"HD2_DistArbitratorFuzz","Arbitrator Fuzz"},
  {"HD2_DistTriangleFuzz","Triangle Fuzz"},
  {"HD2_DistCompulsiveDrive","Compulsive Drive"},
  {"HD2_DistScream808","Scream 808"},
  {"HD2_DistMinotaur","Minotaur"},
  {"HD2_DistMegaphone","Megaphone"},
  {"HD2_DistVerminDist","Vermin Dist"},
  {"HD2_DistTycoctaviaFuzz","Tycoctavia Fuzz"},
  {"HD2_DistIndustrialFuzz","Industrial Fuzz"},
  {"HD2_DistBitcrusher","Bitcrusher"},
  {"HD2_DistKWB","KWB"},
  {"HD2_DistTeemah","Teemah!"},
  {"HD2_DistWringerFuzz","Wringer Fuzz"},
  {"HD2_DistStuporOD","Stupor OD"},
  {"HD2_DistClawthornDrive","Clawthorn Drive"},
  {"HD2_DistObsidian7000","Obsidian 7000"},
  {"HD2_DistKinkyBoost","Kinky Boost"},
  {"HD2_DistThrifterFuzz","Thrifter Fuzz"},
  {"HD2_DM4TubeDrive","Tube Drive"},
  {"HD2_DM4Screamer","Screamer"},
  {"HD2_DM4Overdrive","Overdrive"},
  {"HD2_DM4ClassicDistortion","Classic Dist"},
  {"HD2_DM4HeavyDistortion","Heavy Dist"},
  {"HD2_DM4ColorDrive","Colordrive"},
  {"HD2_DM4BuzzSaw","Buzz Saw"},
  {"HD2_DM4FacialFuzz","Facial Fuzz"},
  {"HD2_DM4JumboFuzz","Jumbo Fuzz"},
  {"HD2_DM4FuzzPi","Fuzz Pi"},
  {"HD2_DM4JetFuzz","Jet Fuzz"},
  {"HD2_DM4Line6Drive","L6 Drive"},
  {"HD2_DM4Line6Distortion","L6 Distortion"},
  {"HD2_DM4SubOctFuzz","Sub Oct Fuzz"},
  {"HD2_DM4OctaveFuzz","Octave Fuzz"},
  {"HD2_DistDeezOneMod","Deez One Mod"},
  {"HD2_DistDeezOneVintage","Deez One Vintage"},
  {"HD2_DistDerangedMaster","Deranged Master"},
  {"HD2_DistAmpegScramblerOD","Ampeg Scrambler"},
  {"HD2_DistZeroAmpBassDI","ZeroAmp Bass DI"},
  {"HD2_DistDhyanaDrive","Dyhana Drive"},
  {"HD2_DistHeirApparent","Heir Apparent"},
  {"HD2_DistToneSovereign","Tone Sovereign"},
  {"HD2_DistAlpacaRouge","Alpaca Rouge"},
  {"HD2_DistXenomorphFuzz","Xenomorph Fuzz"},
  {"HD2_DistLegendaryDrive","Legendary Drive"},
  {"HD2_DistRamsHead","Bighorn Fuzz"},
  {"HD2_DistHorizonDrive","Horizon Drive"},
  {"HD2_DistSwedishChainsaw","Swedish Chainsaw"},
  {"HD2_DistBallisticFuzz","Ballistic Fuzz"},
  {"HD2_DistPocketFuzz","Pocket Fuzz"},
  {"HD2_DistRatatouilleDist","Ratatouille Dist"},
  {"Line6BronzeMaster","Bronze Master"},
  {"KillerZ","Killer Z"},
  {"HD2_DistVitalDist","Vital Dist"},
  {"HD2_DistVitalBoost","Vital Boost"},
  {"HD2_DistPillars","Pillars"},
  {"HD2_DistDarkDoveFuzz","Dark Dove Fuzz"},
  {"HD2_DistPrizeDrive","Prize Drive"},
  {"HD2_DistRegalBassDI","Regal Bass DI"},
  {"HD2_ReverbPlate","Plate"},
  {"HD2_ReverbRoom","Room"},
  {"HD2_ReverbHall","Hall"},
  {"HD2_ReverbCave","Cave"},
  {"HD2_Reverb63Spring","'63 Spring"},
  {"HD2_ReverbOcto","Octo"},
  {"HD2_ReverbChamber","Chamber"},
  {"HD2_ReverbDucking","Ducking"},
  {"HD2_ReverbTile","Tile"},
  {"HD2_ReverbEcho","Echo"},
  {"HD2_ReverbSpring","Spring"},
  {"HD2_ReverbParticle","Particle Verb"},
  {"HD2_ReverbDoubleTank","Double Tank"},
  {"HD2_ReverbGlitz","Glitz"},
  {"HD2_ReverbGanymede","Ganymede"},
  {"HD2_ReverbSearchlights","Searchlights"},
  {"HD2_ReverbPlateaux","Plateaux"},
  {"HD2_ReverbHxSpring","Hot Springs"},
  {"VIC_ReverbRotating","Dynamic Hall"},
  {"VIC_DynPlate","Dynamic Plate"},
  {"VIC_ReverbDynRoom","Dynamic Room"},
  {"VIC_ReverbShimmer","Shimmer"},
  {"VIC_ReverbDynAmbience","Dynamic Ambience"},
  {"VIC_ReverbDynBloom","Dynamic Bloom"},
  {"HD2_ReverbNonLinear","Nonlinear"},
  {"HD2_EQGraphic10Band","10 Band Graphic"},
  {"HD2_EQParametric","Parametric"},
  {"HD2_EQLowCutHighCut","Low and High Cut"},
  {"HD2_EQSimple3Band","Simple EQ"},
  {"HD2_CaliQ","Cali Q Graphic"},
  {"HD2_EQLowShelfHighShelf","Low/High Shelf"},
  {"HD2_EQSimpleTilt","Simple Tilt"},
  {"L6SPB_AcousGtrSim","Acoustic Sim"},
  {"HD2_FXLoopMono1","FX Loop 1"},
  {"HD2_FXLoopMono2","FX Loop 2"},
  {"HD2_FXLoopMono3","FX Loop 3"},
  {"HD2_FXLoopMono4","FX Loop 4"},
  {"HD2_FXLoopStereo1_2","FX Loop 1/2"},
  {"HD2_FXLoopStereo3_4","FX Loop 3/4"},
  {"HD2_SendMono1","Send 1"},
  {"HD2_SendMono2","Send 2"},
  {"HD2_SendMono3","Send 3"},
  {"HD2_SendMono4","Send 4"},
  {"HD2_SendStereo1_2","Send 1/2"},
  {"HD2_SendStereo3_4","Send 3/4"},
  {"HD2_ReturnMono1","Return 1"},
  {"HD2_ReturnMono2","Return 2"},
  {"HD2_ReturnMono3","Return 3"},
  {"HD2_ReturnMono4","Return 4"},
  {"HD2_ReturnStereo1_2","Return 1/2"},
  {"HD2_ReturnStereo3_4","Return 3/4"},
  {"HD2_FilterMysterFilter","Mystery Filter"},
  {"HD2_FilterMutantFilter","Mutant Filter"},
  {"HD2_FilterAutoFilter","Auto Filter"},
  {"HD2_FM4QFilter","Q Filter"},
  {"HD2_FM4Seeker","Seeker"},
  {"HD2_FM4ObiWah","Obi Wah"},
  {"HD2_FM4TronUp","Tron Up"},
  {"HD2_FM4TronDown","Tron Down"},
  {"HD2_FM4Throbber","Throbber"},
  {"HD2_FM4SlowFilter","Slow Filter"},
  {"HD2_FM4CometTrails","Comet Trails"},
  {"HD2_FM4SpinCycle","Spin Cycle"},
  {"HD2_FM4VTron","V Tron"},
  {"HD2_FM4VoiceBox","Voice Box"},
  {"HD2_FilterAshevillePattrn","Asheville Pattrn"},
  {"HD2_VolPanGain","Gain"},
  {"HD2_VolPanPan","Pan"},
  {"HD2_VolPanVol","Volume"},
  {"HD2_VolPanStereoWidth","Stereo Width"},
  {"HD2_VolPanStereoImager","Stereo Imager"},
  {"@global_params","@global_params"},
  {"@dt","@dt"},
  {"@powercab","@powercab"},
  {"@variax","@variax"},
  {"HD2_ImpulseResponse1024","IR 1024"},
  {"HD2_ImpulseResponse2048","IR 2048"},
  {"HD2_Looper","6 Switch Looper"},
  {"HD2_LooperOneSwitch","1 Switch Looper"},
  {"ShufflingLooper","Shuffling Looper"},
  {"VIC_LooperShuffling","Shuffling Looper"},
  {"HD2_ImpulseResponse1024Dual","IR 1024"},
  {"HD2_WahTeardrop310","Teardrop 310"},
  {"HD2_WahUKWah846","UK Wah 846"},
  {"HD2_WahChromeCustom","Chrome Custom"},
  {"HD2_WahChrome","Chrome"},
  {"HD2_WahColorful","Colorful"},
  {"HD2_WahConductor","Conductor"},
  {"HD2_WahFassel","Fassel"},
  {"HD2_WahThroaty","Throaty"},
  {"HD2_WahVettaWah","Vetta Wah"},
  {"HD2_WahWeeper","Weeper"},
  {"HD2_WahTeardropBassQ","Teardrop Bass Q"},
  {"HD2_GateNoiseGate","Noise Gate"},
  {"HD2_GateHardGate","Hard Gate"},
};

/* ------------------------------------------------------------------ */
/* Dis referans: internetteki topluluk bilgisi (YouTube aciklamalari,   */
/* forum/patch notlari). Sunucu bunlari toplayip --ref ile gecer.        */
/* Satir bicimi:  gain=0.72;amfi=5150;not=...   ('#' ile yorum)          */
/* Gain 0..1'e normalize edilir; amfi adi icinde gecen anahtar kelime    */
/* profil secimini destekler.                                            */
/* ------------------------------------------------------------------ */
typedef struct { double gain; int haveGain; int ampHint; } RefInfo;

/* Amfi ipucu -> profil indeksi (PROFILES sirasina gore) */
static const struct { const char *key; int prof; } AMP_HINTS[] = {
  {"fender",0},{"deluxe",0},{"twin",0},{"vox",1},{"ac30",1},{"ac15",1},
  {"plexi",2},{"marshall",2},{"jcm800",3},{"jcm",3},{"2204",3},{"800",3},
  {"recto",4},{"rectifier",4},{"dual rec",4},{"revv",5},{"5150",6},{"6505",6},
  {"panama",6},{"block letter",6},{"badonk",7},{"boogie",7},{"mark",7},
  {"fuzz",8},{"big muff",8},{"stoner",8},{"doom",8},{"bass",9},{"svt",9},
};

static int ref_load(const char *path, RefInfo *r){
    FILE *f = fopen(path, "rb");
    if(!f){ fprintf(stderr, "UYARI: referans dosyasi okunamadi: %s\n", path); return 0; }
    memset(r, 0, sizeof *r);
    r->ampHint = -1;
    char line[2048];
    double gsum = 0; int gn = 0;
    while(fgets(line, sizeof line, f)){
        if(line[0] == '#') continue;
        char *q = line;
        while(*q){
            char *eq = strchr(q, '=');
            if(!eq) break;
            *eq = 0;
            char *key = q, *val = eq + 1;
            char *semi = strchr(val, ';');
            if(semi) *semi = 0;
            /* anahtar/deger kirp */
            while(*key==' ') key++;
            while(*val==' ') val++;
            size_t vl = strlen(val);
            while(vl && (val[vl-1]=='\n'||val[vl-1]=='\r'||val[vl-1]==' ')) val[--vl] = 0;
            if(!strcasecmp(key, "gain") || !strcasecmp(key, "drive")){
                double g = atof(val);
                if(g > 1.0 && g <= 10.0) g /= 10.0;       /* 0..10 skalasi */
                else if(g > 10.0 && g <= 100.0) g /= 100.0;
                if(g < 0) g = 0; if(g > 1) g = 1;
                gsum += g; gn++;
            } else if(!strcasecmp(key, "amp") || !strcasecmp(key, "amfi")){
                char low[512]; size_t n = 0;
                for(; val[n] && n < sizeof low - 1; n++) low[n] = (char)tolower((unsigned char)val[n]);
                low[n] = 0;
                for(unsigned a = 0; a < sizeof AMP_HINTS/sizeof AMP_HINTS[0]; a++)
                    if(strstr(low, AMP_HINTS[a].key)){ r->ampHint = AMP_HINTS[a].prof; break; }
            }
            if(!semi) break;
            q = semi + 1;
            if(!*q) break;
        }
    }
    fclose(f);
    if(gn){ r->gain = gsum/gn; r->haveGain = 1; }
    return 1;
}

static const ToneProfile PROFILES[] = {
 /* Model adlari line6.com kataloguyla dogrulandi; kabin = amfinin kendi kabini,
  * IR = ayni kabinin IR'li surumu. Fuzz/Bass profillerinde IR karsiligi yok. */
 {"clean_fender","Clean / Fender",   "HD2_AmpUSDeluxeNrm",   "HD2_Cab1x12USDeluxe",   NULL,                                 NULL,                 0.28, 0.45,0.50,0.55,0.45, 0.0},
 {"clean_vox",   "Clean / Vox",      "HD2_AmpEssexA30",      "HD2_Cab2x12SilverBell", NULL,                                 "HD2_DistScream808",  0.32, 0.42,0.52,0.60,0.50, 0.25},
 {"crunch",      "Crunch / Plexi",   "HD2_AmpBritPlexiBrt",  "HD2_Cab4x12Greenback25","HD2_CabMicIr_4x12Greenback25WithPan",  "HD2_DistScream808",  0.48, 0.45,0.50,0.58,0.50, 0.30},
 {"rock",        "Rock / Marshall",  "HD2_AmpBrit2204",      "HD2_Cab4x121960T75",    "HD2_CabMicIr_4x12BritV30WithPan",     "HD2_DistScream808",  0.60, 0.48,0.50,0.55,0.52, 0.35},
 {"hi_gain",     "Hi-Gain / Recto",  "HD2_AmpCaliRectifire", "HD2_Cab4X12CaliV30",    "HD2_CabMicIr_4x12CaliV30WithPan",     "HD2_DistScream808",  0.72, 0.55,0.42,0.52,0.55, 0.40},
 {"hi_gain_mod", "Hi-Gain / Modern", "HD2_AmpRevvGenRed",    "HD2_Cab4X12CaliV30",    "HD2_CabMicIr_4x12CaliV30WithPan",     "HD2_DistScream808",  0.78, 0.52,0.45,0.55,0.58, 0.35},
 {"metal",       "Metal / 5150",     "HD2_AmpPVPanama",      "HD2_Cab4X12CaliV30",    "HD2_CabMicIr_4x12CaliV30WithPan",     "HD2_DistScream808",  0.85, 0.58,0.40,0.55,0.55, 0.30},
 {"metal_boost", "Metal / Boosted",  "HD2_AmpLine6Badonk",   "HD2_Cab4X12CaliV30",    "HD2_CabMicIr_4x12CaliV30WithPan",     "HD2_DistMinotaur",   0.88, 0.55,0.45,0.58,0.60, 0.45},
 {"fuzz",        "Fuzz / Stoner",    "HD2_AmpGSG100",        "HD2_Cab1x12Grammatico5E3", NULL,                               "HD2_DistRamsHead",   0.70, 0.62,0.42,0.48,0.45, 0.55},
 {"bass",        "Bass",             "HD2_AmpSVT4Pro",       "HD2_Cab8x10SVBeast",    NULL,                                 NULL,                 0.40, 0.55,0.50,0.50,0.50, 0.0},
};
#define NPROF ((int)(sizeof(PROFILES)/sizeof(PROFILES[0])))

/* ------------------------------------------------------------------ */
/* Sarki adi -> ton veritabani (songs.txt). Ses analizi gerekmez.       */
/* ------------------------------------------------------------------ */
typedef struct { char artist[96], song[128], prof[32], note[200]; double gain, bass, mid, treble, pres; int level; } SongRec;

static void norm_key(const char *in, char *out, size_t on){
    size_t k = 0; int sp = 0;
    for(; *in && k + 2 < on; in++){
        unsigned char c = (unsigned char)*in;
        if(isalnum(c) || c >= 0x80){ if(sp && k) out[k++] = ' '; sp = 0; out[k++] = (char)tolower(c); }
        else sp = 1;
    }
    out[k] = 0;
}
static char *trim_sp(char *s){
    while(*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while(n && (s[n-1] == ' ' || s[n-1] == '\t' || s[n-1] == '\r' || s[n-1] == '\n')) s[--n] = 0;
    return s;
}
static int word_in(const char *hay, const char *needle){      /* tam kelime/ifade eslesmesi */
    size_t nl = strlen(needle); if(!nl) return 0;
    for(const char *h = hay; (h = strstr(h, needle)); h++){
        int lok = (h == hay) || h[-1] == ' ';
        int rok = h[nl] == 0 || h[nl] == ' ';
        if(lok && rok) return 1;
    }
    return 0;
}
/* level 2 = sanatci+sarki, 1 = sanatci geneli. 0 = yok */
static int song_lookup(const char *dbPath, const char *query, SongRec *out){
    FILE *f = fopen(dbPath, "rb");
    if(!f){ fprintf(stderr, "UYARI: sarki veritabani yok: %s\n", dbPath); return 0; }
    char q[400]; norm_key(query, q, sizeof q);
    char line[1024]; int best = 0;
    while(fgets(line, sizeof line, f)){
        char *l = trim_sp(line);
        if(!*l || *l == '#') continue;
        char *fld[9]; int nf = 0; char *c = l;
        while(nf < 9){ fld[nf++] = c; char *bar = strchr(c, '|'); if(!bar) break; *bar = 0; c = bar + 1; }
        if(nf < 8) continue;
        SongRec r; memset(&r, 0, sizeof r);
        snprintf(r.artist, sizeof r.artist, "%s", trim_sp(fld[0]));
        snprintf(r.song, sizeof r.song, "%s", trim_sp(fld[1]));
        snprintf(r.prof, sizeof r.prof, "%s", trim_sp(fld[2]));
        r.gain = atof(fld[3]); r.bass = atof(fld[4]); r.mid = atof(fld[5]);
        r.treble = atof(fld[6]); r.pres = atof(fld[7]);
        if(nf >= 9) snprintf(r.note, sizeof r.note, "%s", trim_sp(fld[8]));
        char ak[128], sk[160]; norm_key(r.artist, ak, sizeof ak); norm_key(r.song, sk, sizeof sk);
        if(!word_in(q, ak)) continue;
        int lv = 0;
        if(!strcmp(r.song, "*")) lv = 1;
        else if(word_in(q, sk)) lv = 2;
        if(lv > best){ best = lv; r.level = lv; *out = r; }
    }
    fclose(f);
    return best;
}

typedef struct { int idx[2]; double w[2]; double dist; int n; double confidence; double gtrLike; } Blend;

/* Sertlik skoru: v0.1'in kural tabanli ayiricisinin surekli hali.
 * Esikler ayni tutuldu, ama artik esikler arasi yumusak gecis var; boylece
 * "%60 rock + %40 hi-gain" gibi ara tonlar gercekten ara deger uretir. */
static int classify(const Features *ft, Blend *bl){
    double topBands = ft->band[3] + ft->band[4] + ft->band[5];
    double bright = ft->band[4] + ft->band[5] - ft->band[0] - ft->band[1];
    double dist = (2.4 - ft->crest) * 0.9 + (topBands + 300.0) * 0.006 + ft->flatness*2.0
                + (1.0 - ft->harmRatio) * 1.2;
    memset(bl, 0, sizeof *bl);
    bl->dist = dist; bl->n = 1;

    if(ft->centroid < 120 && ft->lowRatio > 0.55 && topBands < -100){ bl->idx[0]=9; bl->w[0]=1; return 9; }
    if(ft->flatness > 0.030 && ft->zcr > 0.012){ bl->idx[0]=8; bl->w[0]=1; return 8; }
    if(bright > 1.0 && dist < 0.88){ bl->idx[0]=1; bl->w[0]=1; return 1; }

    /* dist esikleri v0.1 ile ayni: 0.88 crunch, 1.05 rock, 1.72 hi_gain,
       1.80 hi_gain_mod, 1.87 metal, 1.94 metal_boost */
    const double anchor[7] = {0.60, 0.88, 1.05, 1.72, 1.80, 1.87, 1.94};
    const int    prof[7]   = {0, 2, 3, 4, 5, 6, 7};
    if(dist <= anchor[0]){ bl->idx[0]=0; bl->w[0]=1; return 0; }
    for(int i=0;i<6;i++){
        if(dist > anchor[i] && dist <= anchor[i+1]){
            double t = (dist-anchor[i])/(anchor[i+1]-anchor[i]);
            bl->idx[0]=prof[i]; bl->w[0]=1-t;
            bl->idx[1]=prof[i+1]; bl->w[1]=t;
            if(t > 0.02) bl->n = 2;
            return (t > 0.5) ? prof[i+1] : prof[i];
        }
    }
    bl->idx[0]=7; bl->w[0]=1; return 7;
}

/* Gitara benzeme ve tespit guveni.
 * gercek gitarda: periodicity ~0.15-0.6, harmonik oran > 0.25, 150-1200 Hz
 * payi > 0.3, flatness dusuk. Konusma/ritim/ortam sesinde bunlar coker. */
static double guitar_likeness(const Features *ft){
    double p  = (ft->periodicity - 0.10) / 0.40; if(p < 0) p = 0; if(p > 1) p = 1;
    double h  = (ft->harmRatio - 0.25) / 0.40; if(h < 0) h = 0; if(h > 1) h = 1;
    double g  = (ft->guitarShare - 0.25) / 0.40; if(g < 0) g = 0; if(g > 1) g = 1;
    double f  = (0.030 - ft->flatness) / 0.025; if(f < 0) f = 0; if(f > 1) f = 1;
    double c  = (ft->centroid - 120.0) / 260.0; if(c < 0) c = 0; if(c > 1) c = 1;
    double cd = (4200.0 - ft->centroid) / 3200.0; if(cd < 0) cd = 0; if(cd > 1) cd = 1;
    double s = 0.30*p + 0.24*h + 0.20*g + 0.14*f + 0.07*c + 0.05*cd;
    if(s < 0) s = 0; if(s > 1) s = 1;
    return s;
}

/* 0..1 guven: gitara benzeme + secilen cerceve orani + tonun tek basina
 * oturmasi (blend ne kadar keskinse o kadar emin). */
static double confidence_of(const Features *ft, const Blend *bl, double gtrLike, double usedRatio){
    double a = gtrLike;
    double b = usedRatio; if(b > 1) b = 1;
    double sharp = (bl->n == 2) ? 1.0 - 2.0*fabs(bl->w[0] - 0.5) : 1.0; /* 1 = kesin */
    double c = 0.5 + 0.5*sharp;
    double s = 0.55*a + 0.25*b + 0.20*c;
    if(s < 0) s = 0; if(s > 1) s = 1;
    return s;
}

/* Spektral zarftan amp ton yigini geri cikarimi.
 * Olculen bant egrisinden profilin varsayilan egrisini cikarip, kalan sapmayi
 * bass/mid/treble/presence knoblarina dagitir. */
static void fitEq(const Features *ft, const ToneProfile *p,
                  double *bass, double *mid, double *treble, double *pres){
    double ref[NBANDS];
    ref[0] = -3.0  + (p->bass-0.5)*10.0;
    ref[1] = -6.0  + (p->bass-0.5)*8.0;
    ref[2] = -6.0  + (p->mid-0.5)*10.0;
    ref[3] = -9.0  + (p->mid-0.5)*4.0 + (p->treble-0.5)*6.0;
    ref[4] = -13.0 + (p->treble-0.5)*8.0 + (p->presence-0.5)*4.0;
    ref[5] = -20.0 + (p->presence-0.5)*8.0;

    double mb=0, mr=0;
    for(int b=0;b<NBANDS;b++){ mb += ft->band[b]; mr += ref[b]; }
    mb /= NBANDS; mr /= NBANDS;
    double d[NBANDS];
    for(int b=0;b<NBANDS;b++) d[b] = (ft->band[b]-mb) - (ref[b]-mr);

    const double k = 0.022;  /* dB -> knob */
    double nb = p->bass     + k*(d[0]*1.0 + d[1]*0.7);
    double nm = p->mid      + k*(d[1]*0.5 + d[2]*1.0 + d[3]*0.4);
    double nt = p->treble   + k*(d[3]*0.8 + d[4]*1.0);
    double np = p->presence + k*(d[4]*0.6 + d[5]*1.0);
    if(nb<0.05)nb=0.05;
    if(nb>0.95)nb=0.95;
    if(nm<0.05)nm=0.05;
    if(nm>0.95)nm=0.95;
    if(nt<0.05)nt=0.05;
    if(nt>0.95)nt=0.95;
    if(np<0.05)np=0.05;
    if(np>0.95)np=0.95;
    *bass=nb; *mid=nm; *treble=nt; *pres=np;
}

/* ------------------------------------------------------------------ */
/* .hlx yazici                                                          */
/* ------------------------------------------------------------------ */
static const char *HOST_HEAD =
"{\n"
"  \"schema\" : \"L6Preset\",\n"
"  \"version\" : 6,\n"
"  \"meta\" : {\n"
"    \"name\" : \"%s\",\n"
"    \"application\" : \"HX Edit\",\n"
"    \"modifieddate\" : %ld,\n"
"    \"appversion\" : 58851328,\n"
"    \"build_sha\" : \"\"\n"
"  },\n"
"  \"data\" : {\n"
"    \"device\" : %d,\n"
"    \"device_version\" : 58851328,\n"
"    \"meta\" : {\n"
"      \"name\" : \"%s\",\n"
"      \"application\" : \"HX Edit\",\n"
"      \"appversion\" : 58851328,\n"
"      \"build_sha\" : \"\",\n"
"      \"modifieddate\" : %ld\n"
"    },\n"
"    \"tone\" : ";

static void emit_common_flow(FILE *f, int dsp){
    fprintf(f,
"        \"split\" : { \"@model\" : \"HD2_AppDSPFlowSplitY\", \"@enabled\" : true, \"bypass\" : false, \"@position\" : 0, \"BalanceA\" : 0.5, \"BalanceB\" : 0.5 },\n"
"        \"inputA\" : { \"@model\" : \"HD2_AppDSPFlow1Input\", \"@input\" : %d, \"noiseGate\" : true, \"decay\" : 0.1, \"threshold\" : -60 },\n"
"        \"inputB\" : { \"@model\" : \"HD2_AppDSPFlow2Input\", \"@input\" : %d, \"noiseGate\" : false, \"decay\" : 0.5, \"threshold\" : -48 },\n"
"        \"join\" : { \"@model\" : \"HD2_AppDSPFlowJoin\", \"B Pan\" : 0.5, \"B Level\" : 0, \"A Level\" : 0, \"A Pan\" : 0.5, \"@position\" : 8, \"Level\" : 0, \"@enabled\" : true, \"B Polarity\" : false },\n"
"        \"outputA\" : { \"@model\" : \"HD2_AppDSPFlowOutput\", \"@output\" : 1, \"pan\" : 0.5, \"gain\" : 0 },\n"
"        \"outputB\" : { \"@model\" : \"HD2_AppDSPFlowOutput\", \"@output\" : 0, \"pan\" : 0.5, \"gain\" : 0 }\n",
    dsp, dsp);
}

/* Bir blok: parametre listesi (ad, deger) NULL ile biter.
 * Deger negatifse disarida birakilir. */
/* ------------------------------------------------------------------ */
/* Sanatci stilleri (Archetype: Gojira / Petrucci / Tim Henson ruhu)     */
/* Neural DSP eklentisinin kendisi Helix'te yok; en yakin Helix amfi,    */
/* kabin ve efekt zinciri kurulur. Gain analizden gelir, aralikla sinirli.*/
/* ------------------------------------------------------------------ */
typedef struct {
    const char *key, *label;
    const char *amp, *ampAlt; double altBelow;  /* gain < altBelow ise ampAlt */
    const char *cab, *cabIR;
    const char *drive; double driveAmt;
    double gainMin, gainMax;
    double gateSens;                 /* Horizon Gate hassasiyeti (0..1) */
    int    comp;                     /* 1: sikistirici ekle */
    const char *delay; double dTime, dFb, dMix;
    const char *reverb; double rDecay, rMix;
    double eqLowCut, eqHighCut, eqMidGain;
} Style;

static const Style STYLES[] = {
 {"gojira","Gojira Archetype (Duplantier)",
  "HD2_AmpGermanUbersonic", NULL, 0,
  "HD2_Cab4x12UberV30","HD2_CabMicIr_4x12UberV30WithPan",
  "HD2_DistScream808", 0.30, 0.62, 0.85, 0.80, 0,
  NULL, 0,0,0,
  "HD2_ReverbRoom", 0.30, 0.12, 85, 7500, 1.5},
 {"petrucci","Petrucci Archetype (Mark IV / JP)",
  "HD2_AmpCaliIVLead", NULL, 0,
  "HD2_Cab4X12CaliV30","HD2_CabMicIr_4x12CaliV30WithPan",
  "HD2_DistMinotaur", 0.20, 0.45, 0.78, 0.70, 1,
  "HD2_DelayTransistorTape", 0.45, 0.32, 0.18,
  "HD2_ReverbPlate", 0.45, 0.20, 80, 8000, 2.0},
 {"henson","Tim Henson Archetype (Cherubs/Pink)",
  "HD2_AmpArchetypeLead", "HD2_AmpEssexA30", 0.50,
  "HD2_Cab4X12CaliV30","HD2_CabMicIr_4x12CaliV30WithPan",
  "HD2_DistKinkyBoost", 0.35, 0.28, 0.72, 0.55, 1,
  "HD2_DelayAdriaticDelay", 0.40, 0.30, 0.22,
  "HD2_ReverbHall", 0.55, 0.25, 70, 9000, 0.0},
};
#define NSTYLE ((int)(sizeof(STYLES)/sizeof(STYLES[0])))
static const Style *g_style = NULL;

typedef struct { const char *k; double v; } Param;

static void emit_block(FILE *f, int *first, const char *key, const char *model,
                       int type, const Param *ps, int nps){
    fprintf(f, "%s\n      \"%s\" : { \"@model\" : \"%s\", \"@position\" : %d, "
               "\"@no_snapshot_bypass\" : false, \"@enabled\" : true, \"@path\" : 0, "
               "\"@type\" : %d, \"@stereo\" : false",
            *first ? "" : ",", key, model, atoi(key + 5), type);
    *first = 0;
    for(int i = 0; i < nps; i++)
        fprintf(f, ", \"%s\" : %.4f", ps[i].k, ps[i].v);
    fprintf(f, " }");
}

/* Model bu adla katalogda var mi? */
static int hx_model_ok(const char *id){
    for(unsigned i = 0; i < sizeof(HX_MODELS)/sizeof(HX_MODELS[0]); i++)
        if(!strcmp(HX_MODELS[i].id, id)) return 1;
    return 0;
}

/* Modelin kabul ettigi parametreler (NULL ile biter). NULL donerse kisit yok. */
static const char *const *hx_model_params(const char *id){
    /* Amfiler: ortak govde parametreleri + modele ozgu olanlar */
    static const char *const ampCommon[] = { "Drive","Bass","Mid","Treble","Presence","ChVol","Master",
                                             "Sag","Hum","Ripple","Bias","BiasX", NULL };
    static const char *const ampEssex[]  = { "Drive","Bass","Cut","Treble","Presence","ChVol","Master",
                                             "Sag","Hum","Ripple","Bias","BiasX", NULL };
    static const char *const ampRevv[]   = { "Drive","Bass","Mid","Treble","Presence","ChVol","Master",
                                             "Resonance","Aggression","Sag","Hum","Ripple","Bias","BiasX", NULL };
    static const char *const ampBadonk[] = { "Drive","Bass","Mid","Treble","Presence","ChVol","Master",
                                             "Depth","Sag","Bias","BiasX", NULL };
    static const char *const ampGSG[]    = { "Drive","Bass","Mid","Treble","Presence","ChVol","Master",
                                             "MidSwitch","JazzRock","ODSwitch","ODDrive","ODLevel","Bright",
                                             "FETBoost","PAB","Sag","Hum","Ripple","Bias","BiasX", NULL };
    static const char *const ampSVT[]    = { "Drive","Bass","Mid","MidFreq","Treble","ChVol","Master",
                                             "UltraLo","UltraHi","Bright","EQ","33Hz","80Hz","150Hz","300Hz",
                                             "600Hz","900Hz","2kHz","5kHz","8kHz","EQLevel", NULL };
    static const char *const ampCaliLead[] = { "LeadGain","LeadDrive","Bass","Mid","Treble","ChVol","Presence","Master",
                                             "Sag","Ripple","Bias","BiasX", NULL };
    static const char *const ampUber[]   = { "Drive","Bass","Mid","Treble","Presence","ChVol","Master",
                                             "Sag","Ripple","Bias","BiasX", NULL };
    static const char *const ampArch[]   = { "Drive","Bass","Mid","Treble","Presence","ChVol","Master",
                                             "Sag","Hum","Ripple","Bias","BiasX","Depth", NULL };
    static const char *const distKinky[] = { "Drive", NULL };
    static const char *const distDrive[] = { "Drive","Tone","Level", NULL };
    static const char *const distGain[]  = { "Gain","Tone","Level", NULL };
    static const char *const distSustain[]= { "Sustain","Tone","Level", NULL };
    static const char *const distFuzz[]  = { "Fuzz","Level", NULL };
    if(!strncmp(id, "HD2_Amp", 7)){
        if(!strcmp(id, "HD2_AmpEssexA30"))   return ampEssex;
        if(!strcmp(id, "HD2_AmpCaliIVLead")) return ampCaliLead;
        if(!strcmp(id, "HD2_AmpGermanUbersonic") || !strcmp(id, "HD2_AmpLine6Elektrik")) return ampUber;
        if(!strcmp(id, "HD2_AmpArchetypeLead")) return ampArch;
        if(!strcmp(id, "HD2_AmpRevvGenRed")) return ampRevv;
        if(!strcmp(id, "HD2_AmpLine6Badonk"))return ampBadonk;
        if(!strcmp(id, "HD2_AmpGSG100"))     return ampGSG;
        if(!strcmp(id, "HD2_AmpSVT4Pro"))    return ampSVT;
        return ampCommon;
    }
    if(!strcmp(id, "HD2_DistKinkyBoost")) return distKinky;
    if(!strcmp(id, "HD2_DistScream808") || !strcmp(id, "HD2_DistMinotaur") ||
       !strcmp(id, "HD2_DistTeemah")    || !strcmp(id, "HD2_DistKinkyBoost")) return distGain;
    if(!strcmp(id, "HD2_DistRamsHead")  || !strcmp(id, "HD2_DistTriangleFuzz") ||
       !strcmp(id, "HD2_DistWringerFuzz")) return distSustain;
    if(!strcmp(id, "HD2_DistArbitratorFuzz")) return distFuzz;
    if(!strncmp(id, "HD2_Dist", 9) || !strncmp(id, "HD2_DM4", 7)) return distDrive;
    return NULL;   /* kabin vb: kendi parametreleriyle yazilir */
}

/* Tek blok satiri (virgul ayri yazilir). Parametreler modelin kabul
 * ettikleriyle sinirlanir; yoksa cihaz preseti reddediyor. */
static void emit_block_line(FILE *f, const char *indent, const char *key, const char *model,
                            int type, const Param *ps, int nps){
    if(!hx_model_ok(model))
        fprintf(stderr, "UYARI: '%s' Helix katalogunda yok, HX Edit bu preseti acmaz.\n", model);
    fprintf(f, "%s\"%s\" : { \"@model\" : \"%s\", \"@position\" : %d, "
               "\"@no_snapshot_bypass\" : false, \"@enabled\" : true, \"@path\" : 0, "
               "\"@type\" : %d, \"@stereo\" : false",
            indent, key, model, atoi(key + 5), type);
    const char *const *allowed = hx_model_params(model);
    for(int i = 0; i < nps; i++){
        int ok = 1;
        if(allowed){
            ok = 0;
            for(int a = 0; allowed[a]; a++)
                if(!strcmp(allowed[a], ps[i].k)){ ok = 1; break; }
        }
        if(ok) fprintf(f, ", \"%s\" : %.4f", ps[i].k, ps[i].v);
    }
    fprintf(f, " }");
}

static int write_hlx(const char *out, const char *name, const ToneProfile *p, int useIR,
                     const Device *dev, double bass, double mid, double treble, double pres,
                     char snapName[][48], int snapCount, int snapIdx){
    FILE *f = fopen(out, "wb");
    if(!f){ fprintf(stderr,"HATA: yazilamadi: %s\n", out); return 0; }

    long now = (long)time(NULL);
    fprintf(f, HOST_HEAD, name, now, dev->deviceId, name, now);
    fprintf(f, "{\n");

    /* --- sabit bolumler: variax / dt / powercab / global --- */
    fprintf(f, "    \"variax\" : { \"@model\" : \"@variax\", \"@variax_model\" : 0, \"@variax_str1level\" : 1, \"@variax_str2level\" : 1, \"@variax_str3level\" : 1, \"@variax_str4level\" : 1, \"@variax_str5level\" : 1, \"@variax_str6level\" : 1, \"@variax_lockctrls\" : 0, \"@variax_magmode\" : true, \"@variax_toneknob\" : 0, \"@variax_volumeknob\" : 0, \"@variax_customtuning\" : false },\n");
    fprintf(f, "    \"dtdual\" : { \"@model\" : \"@dt\", \"@dt_topology\" : 0, \"@dt_tubeconfig\" : 0, \"@dt_channel\" : 0, \"@dt_reverb\" : 1, \"@dt_poweramp\" : 1, \"@dt_12ax7boost\" : 0, \"@dt_bplusvoltage\" : 0, \"@dt_feedbackcap\" : 0, \"@dt_revmix\" : 0.25 },\n");
    fprintf(f, "    \"dt0\" : { \"@model\" : \"@dt\", \"@dt_topology\" : 0, \"@dt_tubeconfig\" : 0, \"@dt_channel\" : 0, \"@dt_reverb\" : 1, \"@dt_poweramp\" : 1, \"@dt_12ax7boost\" : 0, \"@dt_bplusvoltage\" : 0, \"@dt_feedbackcap\" : 0, \"@dt_revmix\" : 0.25 },\n");
    fprintf(f, "    \"dt1\" : { \"@model\" : \"@dt\", \"@dt_topology\" : 0, \"@dt_tubeconfig\" : 0, \"@dt_channel\" : 0, \"@dt_reverb\" : 1, \"@dt_poweramp\" : 1, \"@dt_12ax7boost\" : 0, \"@dt_bplusvoltage\" : 0, \"@dt_feedbackcap\" : 0, \"@dt_revmix\" : 0.25 },\n");
    fprintf(f, "    \"powercabdual\" : { \"@model\" : \"@powercab\", \"@powercab_color\" : 0, \"@powercab_mic\" : 0, \"@powercab_flatlevel\" : 0, \"@powercab_irlevel\" : -18, \"@powercab_hicut\" : 20100, \"@powercab_lowcut\" : 19.9, \"@powercab_distance\" : 3.5, \"@powercab_speakerlevel\" : -15, \"@powercab_userir\" : 0, \"@powercab_speaker\" : 0 },\n");
    fprintf(f, "    \"powercab0\" : { \"@model\" : \"@powercab\", \"@powercab_color\" : 0, \"@powercab_mic\" : 0, \"@powercab_flatlevel\" : 0, \"@powercab_irlevel\" : -18, \"@powercab_hicut\" : 20100, \"@powercab_lowcut\" : 19.9, \"@powercab_distance\" : 3.5, \"@powercab_speakerlevel\" : -15, \"@powercab_userir\" : 0, \"@powercab_speaker\" : 0 },\n");
    fprintf(f, "    \"powercab1\" : { \"@model\" : \"@powercab\", \"@powercab_color\" : 0, \"@powercab_mic\" : 0, \"@powercab_flatlevel\" : 0, \"@powercab_irlevel\" : -18, \"@powercab_hicut\" : 20100, \"@powercab_lowcut\" : 19.9, \"@powercab_distance\" : 3.5, \"@powercab_speakerlevel\" : -15, \"@powercab_userir\" : 0, \"@powercab_speaker\" : 0 },\n");
    fprintf(f, "    \"global\" : { \"@model\" : \"@global_params\", \"@PowercabVoicing\" : 0, \"@topology0\" : \"A\", \"@cursor_dsp\" : 0, \"@PowercabMode\" : 0, \"@guitarpad\" : 0, \"@pedalstate\" : 2, \"@cursor_group\" : \"block0\", \"@DtSelect\" : 2, \"@tempo\" : 120, \"@current_snapshot\" : 0, \"@topology1\" : \"A\", \"@PowercabSelect\" : 2, \"@guitarinputZ\" : 0 },\n");
    fprintf(f, "    \"irUuidTable\" : {},\n");
    fprintf(f, "    \"controller\" : {},\n");
    fprintf(f, "    \"footswitch\" : {},\n");

    /* --- dsp0: input -> [drive] -> amp -> cab -> output ---
     * Kabin, amfinin kendi kabini (profil) ya da -ir verildiyse IR modeli.
     * IR modeli yoksa kabin modeli kullanilir; cihaz bilinmeyen model kabul etmez. */
    const char *cabModel = (useIR && p->cabIR) ? p->cabIR : p->cab;
    int hasCab = cabModel && *cabModel;
    /* zincir: [gate] [comp] [drive] amp [cab] [eq] [delay] [reverb]
     * (stil secili degilse eski: [drive] amp [cab]) */
    const Style *st = g_style;
    enum { K_GATE, K_COMP, K_DRIVE, K_AMP, K_CAB, K_EQ, K_DELAY, K_REV };
    int kinds[10], nk = 0;
    if(st) kinds[nk++] = K_GATE;
    if(st && st->comp) kinds[nk++] = K_COMP;
    if(p->drive) kinds[nk++] = K_DRIVE;
    kinds[nk++] = K_AMP;
    if(hasCab) kinds[nk++] = K_CAB;
    if(st) kinds[nk++] = K_EQ;
    if(st && st->delay) kinds[nk++] = K_DELAY;
    if(st && st->reverb) kinds[nk++] = K_REV;
    /* cihazin blok sinirini asarsa once EQ, sonra comp, sonra reverb atilir */
    int drops[3] = { K_EQ, K_COMP, K_REV };
    for(int d = 0; d < 3 && nk > dev->maxBlocks; d++){
        for(int i = 0; i < nk; i++) if(kinds[i] == drops[d]){
            for(int j = i; j < nk-1; j++) kinds[j] = kinds[j+1];
            nk--; break;
        }
    }
    int nblk = nk;
    fprintf(f, "    \"dsp0\" : {\n");
    emit_common_flow(f, 0);
    fprintf(f, ",\n");

    for(int i = 0; i < nk; i++){
        char key[16]; snprintf(key, sizeof key, "block%d", i);
        switch(kinds[i]){
        case K_GATE: {
            Param ps[3] = { {"Mode", 1}, {"Sensitivity", st->gateSens}, {"Level", 0} };
            emit_block_line(f, "      ", key, "HD2_GateHorizonGate", 0, ps, 3);
            break; }
        case K_COMP: {
            Param ps[3] = { {"Compression", 0.40}, {"Release", 0.25}, {"Level", 0.65} };
            emit_block_line(f, "      ", key, "HD2_CompressorOptoComp", 0, ps, 3);
            break; }
        case K_DRIVE: {
            Param ps[6];
            /* her drive ailesi kendi dugme adini kullanir; kabul edilmeyen atilir */
            ps[0] = (Param){"Drive", p->driveAmt};
            ps[1] = (Param){"Gain",  p->driveAmt};
            ps[2] = (Param){"Fuzz",  p->driveAmt};
            ps[3] = (Param){"Sustain", p->driveAmt};
            ps[4] = (Param){"Tone", 0.55};
            ps[5] = (Param){"Level", 0.60};
            emit_block_line(f, "      ", key, p->drive, 0, ps, 6);
            break; }
        case K_AMP: {
            Param ps[14]; int n = 0;
            ps[n++] = (Param){"Drive", p->gain};
            ps[n++] = (Param){"LeadGain", p->gain};
            ps[n++] = (Param){"LeadDrive", 0.50};
            ps[n++] = (Param){"Bass", bass};
            ps[n++] = (Param){"Mid", mid};
            ps[n++] = (Param){"Treble", treble};
            ps[n++] = (Param){"Presence", pres};
            ps[n++] = (Param){"ChVol", 0.85};
            ps[n++] = (Param){"Master", 1.0};
            ps[n++] = (Param){"Sag", 0.5};
            ps[n++] = (Param){"Hum", 0.5};
            ps[n++] = (Param){"Ripple", 0.5};
            emit_block_line(f, "      ", key, p->amp, 1, ps, n);
            break; }
        case K_CAB:
            /* kabin blogu ve cab0 referansi ayni model olmali */
            fprintf(f, "      \"%s\" : { \"@model\" : \"%s\", \"@position\" : %d, \"@no_snapshot_bypass\" : false, \"@enabled\" : true, \"@path\" : 0, \"@type\" : 4, \"@cab\" : \"cab0\", \"@mic\" : 5, \"LowCut\" : 80, \"HighCut\" : 8000, \"Distance\" : 3.0, \"Level\" : 0%s }",
                    key, cabModel, i, strstr(cabModel,"MicIr") ? "" : ", \"EarlyReflections\" : 0");
            fprintf(f, ",\n      \"cab0\" : { \"@model\" : \"%s\", \"@mic\" : 5, \"LowCut\" : 80, \"HighCut\" : 8000, \"Distance\" : 3.0, \"Level\" : 0, \"@enabled\" : true%s }", cabModel, strstr(cabModel,"MicIr") ? "" : ", \"EarlyReflections\" : 0");
            break;
        case K_EQ: {
            Param ps[5] = { {"LowCut", st->eqLowCut}, {"HighCut", st->eqHighCut},
                            {"MidFreq", 800}, {"MidGain", st->eqMidGain}, {"Level", 0} };
            emit_block_line(f, "      ", key, "HD2_EQParametric", 0, ps, 5);
            break; }
        case K_DELAY: {
            Param ps[5] = { {"Time", st->dTime}, {"Feedback", st->dFb}, {"Mix", st->dMix}, {"Level", 0}, {"TempoSync1", 0} };
            emit_block_line(f, "      ", key, st->delay, 7, ps, 4);
            break; }
        case K_REV: {
            Param ps[3] = { {"Decay", st->rDecay}, {"Mix", st->rMix}, {"Level", 0} };
            emit_block_line(f, "      ", key, st->reverb, 7, ps, 3);
            break; }
        }
        fprintf(f, (i < nk-1) ? ",\n" : "\n");
    }
    fprintf(f, "    },\n");

    /* --- dsp1: cok yollu cihazlarda bos ikinci yol --- */
    if(dev->paths > 1){
        fprintf(f, "    \"dsp1\" : {\n");
        emit_common_flow(f, 1);
        fprintf(f, "\n    },\n");
    }

    /* --- snapshot'lar: kullanilanlar serbest, kalanlar gecersiz/bos --- */
    for(int s2 = 0; s2 < dev->snapshots; s2++){
        const char *sep = (s2 < dev->snapshots - 1) ? "," : "";
        if(s2 < snapCount){
            fprintf(f, "    \"snapshot%d\" : { \"@name\" : \"%s\", \"@tempo\" : 120, \"@valid\" : true, \"@pedalstate\" : 2, \"@ledcolor\" : 0, \"blocks\" : { \"dsp0\" : {",
                    s2, snapName[s2]);
            for(int b = 0; b < nblk; b++) fprintf(f, " \"block%d\" : true%s", b, (b < nblk-1) ? "," : "");
            fprintf(f, " } }, \"controllers\" : {} }%s\n", sep);
        } else {
            fprintf(f, "    \"snapshot%d\" : { \"@name\" : \"SNAPSHOT %d\", \"@tempo\" : 120, \"@valid\" : false, \"@pedalstate\" : 2, \"@ledcolor\" : 0, \"blocks\" : {}, \"controllers\" : {} }%s\n",
                    s2, s2 + 1, sep);
        }
    }
    fprintf(f, "  }\n");
    fprintf(f, "  }\n}\n");
    fclose(f);
    return 1;
}


/* ------------------------------------------------------------------ */
/* Neural DSP Archetype eklenti presetleri (Gojira / Petrucci X /        */
/* Tim Henson X). Dosya, JUCE ValueTree ikili bicimindedir; kurulu       */
/* eklentinin kendi Default.xml'i sablon alinip degerleri yamalanir.     */
/* ------------------------------------------------------------------ */
typedef struct { char k[80]; unsigned char *v; size_t vl; } NdProp;
typedef struct NdNode {
    char name[80];
    NdProp *p; int np;
    struct NdNode **c; int nc;
} NdNode;

static int nd_cstr(const unsigned char *b, size_t n, size_t *i, char *out, size_t on){
    size_t j = *i, k = 0;
    while(j < n && b[j]){ if(k + 1 < on) out[k++] = (char)b[j]; j++; }
    if(j >= n) return 0;
    out[k] = 0; *i = j + 1; return 1;
}
static int nd_ci(const unsigned char *b, size_t n, size_t *i, size_t *out){
    if(*i >= n) return 0;
    size_t l = b[(*i)++], v = 0;
    if(l > 8 || *i + l > n) return 0;
    for(size_t k = 0; k < l; k++) v |= (size_t)b[*i + k] << (8*k);
    *i += l; *out = v; return 1;
}
static NdNode *nd_parse(const unsigned char *b, size_t n, size_t *i){
    NdNode *t = calloc(1, sizeof *t);
    size_t cnt;
    if(!t || !nd_cstr(b, n, i, t->name, sizeof t->name) || !nd_ci(b, n, i, &cnt)) return NULL;
    t->p = calloc(cnt ? cnt : 1, sizeof(NdProp));
    for(size_t k = 0; k < cnt; k++){
        size_t sz;
        if(!nd_cstr(b, n, i, t->p[k].k, sizeof t->p[k].k) || !nd_ci(b, n, i, &sz) || *i + sz > n) return NULL;
        t->p[k].v = malloc(sz ? sz : 1); memcpy(t->p[k].v, b + *i, sz); t->p[k].vl = sz; *i += sz;
        t->np++;
    }
    if(!nd_ci(b, n, i, &cnt)) return NULL;
    t->c = calloc(cnt ? cnt : 1, sizeof(NdNode*));
    for(size_t k = 0; k < cnt; k++){
        NdNode *ch = nd_parse(b, n, i);
        if(!ch) return NULL;
        t->c[t->nc++] = ch;
    }
    return t;
}
static void nd_wci(FILE *f, size_t v){
    unsigned char buf[9]; int l = 0;
    while(v){ buf[1 + l++] = (unsigned char)(v & 0xff); v >>= 8; }
    buf[0] = (unsigned char)l; fwrite(buf, 1, 1 + (size_t)l, f);
}
static void nd_write(FILE *f, const NdNode *t){
    fwrite(t->name, 1, strlen(t->name) + 1, f);
    nd_wci(f, (size_t)t->np);
    for(int k = 0; k < t->np; k++){
        fwrite(t->p[k].k, 1, strlen(t->p[k].k) + 1, f);
        nd_wci(f, t->p[k].vl);
        fwrite(t->p[k].v, 1, t->p[k].vl, f);
    }
    nd_wci(f, (size_t)t->nc);
    for(int k = 0; k < t->nc; k++) nd_write(f, t->c[k]);
}
static void nd_setraw(NdProp *pr, int type, const void *d, size_t dl){
    free(pr->v);
    pr->v = malloc(dl + 1); pr->v[0] = (unsigned char)type; memcpy(pr->v + 1, d, dl);
    pr->vl = dl + 1;
}
/* metin degerli ozellik (Petrucci/Henson): ilk eslesen anahtar */
static int nd_set_str(NdNode *t, const char *key, const char *val){
    for(int k = 0; k < t->np; k++)
        if(!strcmp(t->p[k].k, key)){
            /* yalniz metin (tip 5) ozellikler degistirilir */
            if(t->p[k].vl && t->p[k].v[0] == 5){ nd_setraw(&t->p[k], 5, val, strlen(val) + 1); return 1; }
            return 0;
        }
    for(int k = 0; k < t->nc; k++) if(nd_set_str(t->c[k], key, val)) return 1;
    return 0;
}
static int nd_set_num(NdNode *t, const char *key, double v){
    char b[40]; snprintf(b, sizeof b, "%.4g", v);
    return nd_set_str(t, key, b);
}
static int nd_set_bool(NdNode *t, const char *key, int on){ return nd_set_str(t, key, on ? "true" : "false"); }
/* Gojira: <PARAM id=... value=double> */
static int nd_param(NdNode *t, const char *id, double v){
    for(int k = 0; k < t->nc; k++){
        NdNode *c = t->c[k];
        if(strcmp(c->name, "PARAM")) continue;
        int match = 0;
        for(int q = 0; q < c->np; q++)
            if(!strcmp(c->p[q].k, "id") && c->p[q].vl > 1 && !strcmp((const char*)c->p[q].v + 1, id)) match = 1;
        if(!match) continue;
        for(int q = 0; q < c->np; q++)
            if(!strcmp(c->p[q].k, "value")){ nd_setraw(&c->p[q], 4, &v, 8); return 1; }
    }
    return 0;
}
static double nd_clamp(double v){ return v < 0 ? 0 : (v > 1 ? 1 : v); }

/* plugin: "gojira" | "petrucci" | "henson". 1 = yazildi. */
static int ndsp_write(const char *plugin, const ToneProfile *p, double bass, double mid,
                      double treble, double pres, const char *presetName, const char *outPath){
    const char *dir, *kind;
    if(!strcmp(plugin, "gojira"))        { dir = "Archetype Gojira";        kind = "G"; }
    else if(!strcmp(plugin, "petrucci")) { dir = "Archetype Petrucci X";    kind = "P"; }
    else if(!strcmp(plugin, "henson"))   { dir = "Archetype Tim Henson X";  kind = "H"; }
    else return 0;
    const char *pd = getenv("ProgramData"); if(!pd) pd = "C:\\ProgramData";
    char tpl[600]; snprintf(tpl, sizeof tpl, "%s\\Neural DSP\\%s\\Default.xml", pd, dir);
    FILE *f = fopen(tpl, "rb");
    if(!f){ fprintf(stderr, "UYARI: %s eklentisi kurulu degil (sablon yok: %s)\n", dir, tpl); return 0; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *buf = malloc((size_t)n + 1);
    if(fread(buf, 1, (size_t)n, f) != (size_t)n){ fclose(f); free(buf); return 0; }
    fclose(f);
    size_t pos = 0;
    NdNode *root = nd_parse(buf, (size_t)n, &pos);
    free(buf);
    if(!root || pos != (size_t)n){ fprintf(stderr, "HATA: %s sablonu cozulemedi\n", dir); return 0; }

    double g = nd_clamp(p->gain);
    /* eklenti knoblari uc degerlerde kullanilmaz: 0.20..0.80 araligina sikistir */
    #define NDEQ(x) ((x) < 0.20 ? 0.20 : ((x) > 0.80 ? 0.80 : (x)))
    bass = NDEQ(bass); mid = NDEQ(mid); treble = NDEQ(treble); pres = NDEQ(pres);
    if(*kind == 'G'){
        /* ampType: 0 clean, 1 rhythm, 2 lead */
        int ch = g < 0.35 ? 0 : (g < 0.62 ? 1 : 2);
        double gl = nd_clamp(0.15 + 0.62*g);
        nd_param(root, "ampType", ch);
        const char *pre[2] = { "rhythmAmp", "leadAmp" };
        for(int i = 0; i < 2; i++){
            char k[64];
            snprintf(k, sizeof k, "%sGain", pre[i]);     nd_param(root, k, gl);
            snprintf(k, sizeof k, "%sBass", pre[i]);     nd_param(root, k, bass);
            snprintf(k, sizeof k, "%sMid", pre[i]);      nd_param(root, k, mid);
            snprintf(k, sizeof k, "%sTreble", pre[i]);   nd_param(root, k, treble);
            snprintf(k, sizeof k, "%sPresence", pre[i]); nd_param(root, k, pres);
        }
        nd_param(root, "cleanAmpBass", bass); nd_param(root, "cleanAmpMid", mid);
        nd_param(root, "cleanAmpTreble", treble);
        nd_param(root, "gateThreshold", -62);
        nd_param(root, "reverbActive", 1); nd_param(root, "reverbDryWet", 0.22);
        nd_param(root, "delayActive", 0);
        nd_param(root, "ampsActive", 1);
        nd_param(root, "cabActive", 1);
        for(int k = 0; k < root->np; k++)
            if(!strcmp(root->p[k].k, "presetNameProp")) nd_setraw(&root->p[k], 5, presetName, strlen(presetName) + 1);
    } else if(*kind == 'P'){
        /* selectedAmp: 0 clean, 1 rhythm, 2 lead */
        int ch = g < 0.45 ? 0 : (g < 0.70 ? 1 : 2);
        nd_set_str(root, "selectedAmp", ch == 0 ? "0" : (ch == 1 ? "1" : "2"));
        double gl = nd_clamp(0.52 + 0.42*g);
        const char *pre[3] = { "clean", "rhythm", "lead" };
        for(int i = 0; i < 3; i++){
            char k[64];
            snprintf(k, sizeof k, "%sGain", pre[i]);
            nd_set_num(root, k, i == 0 ? nd_clamp(0.30 + 0.45*g) : gl);
            snprintf(k, sizeof k, "%sBass", pre[i]);     nd_set_num(root, k, bass);
            snprintf(k, sizeof k, "%sTreble", pre[i]);   nd_set_num(root, k, treble);
            snprintf(k, sizeof k, "%sPresence", pre[i]); nd_set_num(root, k, pres);
            snprintf(k, sizeof k, "%sMid", pre[i]);      nd_set_num(root, k, mid);
            snprintf(k, sizeof k, "%sMiddle", pre[i]);   nd_set_num(root, k, mid);
        }
        nd_set_bool(root, "leadSoar", g >= 0.70);
        nd_set_bool(root, "gateActive", 1); nd_set_num(root, "gateThreshold", -90);
        nd_set_bool(root, "delayActive", ch != 1); nd_set_num(root, "delayMix", 0.22); nd_set_num(root, "delayFeedback", 0.32);
        nd_set_bool(root, "reverbActive", 1);      nd_set_num(root, "reverbMix", 0.14);
        nd_set_str(root, "name", presetName);
    } else {
        /* selectedAmp: 0 acoustic, 1 rhythm (Cherubs), 2 lead (Pink) */
        int ch = g < 0.45 ? 1 : 2;
        nd_set_str(root, "selectedAmp", ch == 1 ? "1" : "2");
        double gl = nd_clamp(0.18 + 0.85*g);
        const char *pre[2] = { "rhythm", "lead" };
        for(int i = 0; i < 2; i++){
            char k[64];
            snprintf(k, sizeof k, "%sGain", pre[i]);     nd_set_num(root, k, gl);
            snprintf(k, sizeof k, "%sBass", pre[i]);     nd_set_num(root, k, bass);
            snprintf(k, sizeof k, "%sTreble", pre[i]);   nd_set_num(root, k, treble);
            snprintf(k, sizeof k, "%sPresence", pre[i]); nd_set_num(root, k, pres);
            snprintf(k, sizeof k, "%sMiddle", pre[i]);   nd_set_num(root, k, mid);
        }
        nd_set_bool(root, "gateActive", 1); nd_set_num(root, "gateThreshold", -75);
        nd_set_bool(root, "delayActive", 1); nd_set_num(root, "delayMix", 0.22); nd_set_num(root, "delayFeedback", 0.30);
        nd_set_bool(root, "reverbActive", 1); nd_set_num(root, "reverbMix", 0.25);
        nd_set_str(root, "name", presetName);
    }
    FILE *o = fopen(outPath, "wb");
    if(!o){ fprintf(stderr, "HATA: yazilamadi: %s\n", outPath); return 0; }
    nd_write(o, root);
    fclose(o);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Basit JSON dogrulayici: uretilen .hlx gercekten gecerli mi?          */
/* String/anahtar/deger ve sus isaretlerini sayar; hata satirini verir. */
/* ------------------------------------------------------------------ */
static int json_check(const char *path){
    FILE *f = fopen(path, "rb");
    if(!f) return 0;
    int depth = 0, line = 1, err = 0, errline = 0;
    int inStr = 0, esc = 0, prevSig = 0;   /* prevSig: son anlamli karakter */
    char want = 0;                          /* 'k' anahtar, 'v' deger bekleniyor */
    int c;
    while((c = fgetc(f)) != EOF){
        if(c == '\n') line++;
        if(inStr){
            if(esc) esc = 0;
            else if(c == '\\') esc = 1;
            else if(c == '"'){
                inStr = 0;
                /* string bitti: anahtar mi deger mi? */
                prevSig = (want == 'k') ? 'k' : 'v';
                want = 0;
            }
            continue;
        }
        if(c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        if(want == 'v'){
            /* deger bekleniyor: " { [ - 0-9 t f n */
            if(c=='"' || c=='{' || c=='[' || c=='-' || (c>='0'&&c<='9') ||
               c=='t' || c=='f' || c=='n'){ want = 0; }
            else if(!err){ err = 1; errline = line; }
        }
        if(c == '{' || c == '['){
            depth++;
            want = (c == '{') ? 'k' : 'v';
            prevSig = c;
        } else if(c == '}' || c == ']'){
            depth--;
            if(depth < 0 && !err){ err = 1; errline = line; }
            prevSig = c;
        } else if(c == '"'){
            inStr = 1;
        } else if(c == ':'){
            if(prevSig != 'k' && !err){ err = 1; errline = line; }
            want = 'v';
        } else if(c == ','){
            if(prevSig == ':' && !err){ err = 1; errline = line; }
            want = 'k';
        }
    }
    fclose(f);
    if(inStr && !err){ err = 1; errline = line; }
    if(depth != 0 && !err){ err = 1; errline = line; }
    if(err){
        fprintf(stderr, "UYARI: %s gecerli JSON degil (satir %d). HX Edit acmayabilir.\n", path, errline);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Cikti klasoru yardimcilari                                          */
/* ------------------------------------------------------------------ */
/* yolun son bileseni (dosya/klasor adi) */
static const char *leaf_of(const char *p){
    const char *b = strrchr(p,'\\'); if(!b) b = strrchr(p,'/');
    return b ? b+1 : p;
}

/* klasoru (gerekirse ara klasorleriyle) olustur; basarili/var ise 1 */
static int make_dirs(const char *path){
    struct stat st;
    if(stat(path, &st) == 0) return (st.st_mode & _S_IFDIR) ? 1 : 0;
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    for(char *p = tmp + 1; *p; p++){
        if(*p=='\\' || *p=='/'){
            char keep = *p; *p = 0;
            struct stat s2;
            if(stat(tmp, &s2) != 0) _mkdir(tmp);
            *p = keep;
        }
    }
    _mkdir(tmp);
    return stat(path, &st) == 0 && (st.st_mode & _S_IFDIR);
}

/* ------------------------------------------------------------------ */
static void usage(void){
    printf("Toanest v" TONX_VER " - sarki -> gitar tonu analizi -> Line 6 Helix .hlx preset\n\n");
    printf("Kullanim:\n  tonx <sarki.wav> [secenekler]\n\n");
    printf("  -o <dosya.hlx>   cikti preset (varsayilan: <outdir>/<giris>.hlx)\n");
  printf("  -outdir <klasor> butun ciktilari bu klasore yaz (yoksa olusturulur)\n");
    printf("  -n \"Preset Adi\"  preset adi\n");
    printf("  -dev <cihaz>     hedef cihaz: hxstomp (varsayilan), hxstomp_xl, helix, helix_lt, native,\n"
           "                   gojira, petrucci, henson (Neural DSP Archetype eklentisi, .xml yazar)\n");
    printf("  -ir              IR/mikrofonlu kabin bloklari kullan\n");
    printf("  -song \"Sanatci - Sarki\"  ses dosyasi olmadan, sarki adindan ton uret (songs.txt)\n");
    printf("  -ref <dosya>     dis referans (YouTube/forum notlari): gain=0.72;amfi=5150\n");
    printf("  -style <ad>      sanatci stili: gojira, petrucci, henson (amfi/kabin/efekt zinciri)\n");
    printf("  -wav <dosya.wav> cikarilan gitar izini WAV olarak yaz\n");
    printf("  -sheet <dosya>   musteri raporu (metin)\n");
    printf("  -csv             analiz degerlerini CSV olarak yaz\n");
    printf("  -json <dosya>    arayuz icin JSON rapor yaz\n");
    printf("  -v               ayrintili cikti\n\n");
    printf("Girdi: WAV (16/24/32-bit PCM veya 32-bit float, mono/stereo).\n");
}

/* Metni yerel kod sayfasindan (CP1254 vb.) UTF-8'e cevir; JSON hep UTF-8 olmali. */
static void local_to_utf8(const char *in, char *out, size_t outn){
    if(!in || !in[0]){ if(outn) out[0] = 0; return; }
    wchar_t w[1200];
    int n = MultiByteToWideChar(CP_ACP, 0, in, -1, w, 1200);
    if(n <= 0){ snprintf(out, outn, "%s", in); return; }
    int k = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)outn, NULL, NULL);
    if(k <= 0) snprintf(out, outn, "%s", in);
}

static void json_escape(const char *s, char *out, size_t n){
    size_t j=0;
    for(size_t i=0; s[i] && j+2<n; i++){
        unsigned char c = (unsigned char)s[i];
        out[j++] = (c=='"' || c=='\\' || c<32) ? '_' : (char)c;
    }
    out[j]=0;
}

/* yol/JS metni icin: ters bolu ve tirnak kacislanir */
static void json_escape_path(const char *s, char *out, size_t n){
    size_t j = 0;
    for(size_t i=0; s[i] && j+2<n; i++){
        if(s[i]=='\\' || s[i]=='"'){ out[j++]='\\'; out[j++]=s[i]; }
        else out[j++] = s[i];
    }
    out[j]=0;
}

int main(int argc, char **argv){
    if(argc < 2){ usage(); return 1; }
    const char *in = NULL, *out = NULL, *name = NULL, *stemPath = NULL, *sheetPath = NULL, *devKey = NULL, *jsonPath = NULL, *outDir = NULL, *refPath = NULL, *styleKey = NULL, *pluginKey = NULL, *songQ = NULL, *songDb = NULL;
    int useIR = 0, csv = 0, verbose = 0;
    for(int i=1;i<argc;i++){
        if(!strcmp(argv[i],"-h")||!strcmp(argv[i],"--help")){ usage(); return 0; }
        else if(!strcmp(argv[i],"-o") && i+1<argc) out = argv[++i];
        else if(!strcmp(argv[i],"-outdir") && i+1<argc) outDir = argv[++i];
        else if(!strcmp(argv[i],"-n") && i+1<argc) name = argv[++i];
        else if(!strcmp(argv[i],"-dev") && i+1<argc) devKey = argv[++i];
        else if(!strcmp(argv[i],"-wav") && i+1<argc) stemPath = argv[++i];
        else if(!strcmp(argv[i],"-sheet") && i+1<argc) sheetPath = argv[++i];
        else if(!strcmp(argv[i],"-ir")) useIR = 1;
        else if(!strcmp(argv[i],"-csv")) csv = 1;
        else if(!strcmp(argv[i],"-v")) verbose = 1;
        else if(!strcmp(argv[i],"-json") && i+1<argc) jsonPath = argv[++i];
        else if(!strcmp(argv[i],"-ref") && i+1<argc) refPath = argv[++i];
        else if(!strcmp(argv[i],"-style") && i+1<argc) styleKey = argv[++i];
        else if(!strcmp(argv[i],"-plugin") && i+1<argc) pluginKey = argv[++i];
        else if(!strcmp(argv[i],"-song") && i+1<argc) songQ = argv[++i];
        else if(!strcmp(argv[i],"-songdb") && i+1<argc) songDb = argv[++i];
        else if(argv[i][0]=='-'){ fprintf(stderr,"Bilinmeyen secenek: %s\n", argv[i]); return 1; }
        else in = argv[i];
    }
    if(!in && !songQ){ usage(); return 1; }
    int songMode = (songQ && *songQ);
    if(songMode) in = songQ;

    const Device *dev = &DEVICES[0];
    /* hedef cihaz olarak Neural DSP eklentisi: sadece eklenti .xml'i yazilir */
    int pluginDev = 0;
    if(devKey && (!strcmp(devKey,"gojira") || !strcmp(devKey,"petrucci") || !strcmp(devKey,"henson"))){
        pluginKey = devKey; pluginDev = 1; devKey = NULL;
    }
    if(devKey){
        dev = NULL;
        for(int i=0;i<NDEV;i++) if(!strcmp(devKey, DEVICES[i].key)) dev = &DEVICES[i];
        if(!dev){ fprintf(stderr,"HATA: bilinmeyen cihaz: %s\n", devKey); return 1; }
    }

    printf("Toanest v" TONX_VER " - ton analizi\n");
    Features ft; memset(&ft,0,sizeof ft);
    float *stem = NULL; int stemN = 0;
    SongRec srec; memset(&srec, 0, sizeof srec);
    int songLevel = 0;
    Blend bl; memset(&bl, 0, sizeof bl);
    int pi;
    if(songMode){
        static char dbBuf[1024];
        if(!songDb){
            DWORD ln = GetModuleFileNameA(NULL, dbBuf, sizeof dbBuf);
            while(ln && dbBuf[ln-1] != '\\' && dbBuf[ln-1] != '/') ln--;
            snprintf(dbBuf + ln, sizeof dbBuf - ln, "songs.txt");
            songDb = dbBuf;
        }
        songLevel = song_lookup(songDb, songQ, &srec);
        pi = 3;                               /* eslesme yoksa varsayilan: rock */
        if(songLevel){
            for(int i = 0; i < NPROF; i++) if(!strcmp(PROFILES[i].id, srec.prof)) pi = i;
            printf("[sarki] veritabaninda bulundu: %s - %s (%s)\n", srec.artist,
                   strcmp(srec.song, "*") ? srec.song : "(sanatci geneli)", srec.note);
        } else printf("[sarki] veritabaninda yok: %s\n", songQ);
        bl.n = 1; bl.idx[0] = pi; bl.w[0] = 1;
    } else {
        if(!analyze(in, &ft, verbose || 1, stemPath ? &stem : NULL, &stemN)) return 2;
        pi = classify(&ft, &bl);
    }
    /* calisma kopyasi: referans birlestirmesi profili degistirebilir,
     * sabit tablo (PROFILES) asla yazilmaz */
    static ToneProfile work;
    work = PROFILES[pi];
    if(songLevel) work.gain = srec.gain;
    const ToneProfile *p = &work;


    double gtrLike = 1.0, usedRatio = 0;
    if(songMode){
        bl.gtrLike = 1.0;
        bl.confidence = songLevel == 2 ? 0.75 : (songLevel == 1 ? 0.55 : 0.30);
    } else {
        gtrLike = guitar_likeness(&ft);
        usedRatio = (double)ft.frames * (FFTN/2) / (double)ft.samples; if(usedRatio > 1) usedRatio = 1;
        bl.gtrLike = gtrLike;
        bl.confidence = confidence_of(&ft, &bl, gtrLike, usedRatio);
    }
    ft.mixConf = bl.confidence;
    if(ft.refFound) bl.confidence = 0.7*bl.confidence + 0.3*(0.5 + 0.5*ft.refConf);
    if(bl.confidence > 1) bl.confidence = 1;
    ft.gtrLike = gtrLike;
    ft.confidence = bl.confidence;
    ft.polyRatio = 1.0 - ft.periodicity;
    int noGuitar = songMode ? 0 : (gtrLike < 0.46 || bl.confidence < 0.30);

    double bass, mid, treble, pres;
    if(songLevel){ bass = srec.bass; mid = srec.mid; treble = srec.treble; pres = srec.pres; }
    else if(songMode){ bass = p->bass; mid = p->mid; treble = p->treble; pres = p->presence; }
    else fitEq(&ft, p, &bass, &mid, &treble, &pres);

    /* Ara ton: iki profil arasinda agirlikli ortalama. Amfi modeli tek olmak
     * zorunda oldugu icin baskin profil secilir, gain/EQ karisimdan gelir. */
    static ToneProfile blended;
    if(bl.n == 2){
        const ToneProfile *a = &PROFILES[bl.idx[0]];
        const ToneProfile *b = &PROFILES[bl.idx[1]];
        double b2,m2,t2,p2;
        fitEq(&ft, b, &b2,&m2,&t2,&p2);
        blended = *a;
        blended.gain = a->gain*bl.w[0] + b->gain*bl.w[1];
        bass   = bass*bl.w[0]   + b2*bl.w[1];
        mid    = mid*bl.w[0]    + m2*bl.w[1];
        treble = treble*bl.w[0] + t2*bl.w[1];
        pres   = pres*bl.w[0]   + p2*bl.w[1];
        p = &blended;
    }
    /* --- dis referanslar (--ref): ses analizini dogrula/duzelt --- */
    static ToneProfile refWork;
    RefInfo ref; memset(&ref, 0, sizeof ref); ref.ampHint = -1;
    ft.refFound = 0; ft.refConf = 0; ft.refCount = 0;
    if(refPath && !songLevel && ref_load(refPath, &ref)){
        int any = 0;
        /* 1) amfi ipucu: profil ses analizinden en fazla 2 adim uzaksa uygula */
        if(ref.ampHint >= 0 && ref.ampHint != pi){
            int d = abs(ref.ampHint - pi);
            if(d <= 2){ pi = ref.ampHint; refWork = PROFILES[pi]; p = &refWork; any = 1; bl.n = 1; bl.idx[0] = pi; bl.w[0] = 1; }
        }
        /* 2) gain: iki kaynagi birlestir (analiz %60, referans %40) */
        if(ref.haveGain){
            double g0 = p->gain;
            refWork = *p;              /* p'nin kendi kopyasi: blend'i de kapsar */
            refWork.gain = 0.6*g0 + 0.4*ref.gain;
            p = &refWork;
            ft.refGain = ref.gain; ft.refCount++;
            if(fabs(g0 - ref.gain) < 0.18) ft.refConf = 1.0;   /* uyumlu */
            else ft.refConf = 0.5;                             /* celiskili */
            any = 1;
        }
        ft.refFound = any;
        if(verbose)
            fprintf(stderr, "  [referans] gain=%s amfi ipucu=%s\n",
                    ref.haveGain ? "var" : "yok", ref.ampHint >= 0 ? PROFILES[ref.ampHint].label : "yok");
    }

    /* --- sanatci stili: amfi/kabin/efekt zinciri stilden, gain+EQ analizden --- */
    static ToneProfile styleWork;
    if(pluginKey && *pluginKey && (!styleKey || !strcmp(styleKey, "auto"))) styleKey = pluginKey;
    if(styleKey && *styleKey && strcmp(styleKey, "auto")){
        for(int i = 0; i < NSTYLE; i++) if(!strcmp(styleKey, STYLES[i].key)) g_style = &STYLES[i];
        if(!g_style){ fprintf(stderr, "HATA: bilinmeyen stil: %s (gojira, petrucci, henson)\n", styleKey); return 1; }
        styleWork = *p;
        double g = p->gain;
        if(g < g_style->gainMin) g = g_style->gainMin;
        if(g > g_style->gainMax) g = g_style->gainMax;
        styleWork.gain = g;
        styleWork.label = g_style->label;
        styleWork.amp = (g_style->ampAlt && g < g_style->altBelow) ? g_style->ampAlt : g_style->amp;
        styleWork.cab = g_style->cab;
        styleWork.cabIR = g_style->cabIR;
        styleWork.drive = g_style->drive;
        styleWork.driveAmt = g_style->driveAmt;
        p = &styleWork;
        pi = 0;
    }

    /* drive bloku amfinin onunde "sıkılastirici": amfi gain'i yukseldikce
     * boost az (0.15), dusukken fazla (0.45) acilir; sabit profil degeri degil
     * analizden gelen gain'e bagli. Fuzz profili kendi degerini korur. */
    if(p->drive && strcmp(p->drive, "HD2_DistRamsHead") && pi != 8){
        static ToneProfile drvWork;
        drvWork = *p;
        double d = 0.45 - 0.30 * p->gain;
        if(g_style) d = 0.5*d + 0.5*p->driveAmt;
        if(d < 0.10) d = 0.10; if(d > 0.55) d = 0.55;
        drvWork.driveAmt = d;
        p = &drvWork;
    }

    if(!songMode){
    printf("\n--- Spektral ozellikler (gitar cerceveleri) ---\n");
    for(int b=0;b<NBANDS;b++) printf("  %-9s %+6.2f dB\n", BAND_N[b], ft.band[b]);
    printf("  egim (tilt)        %+6.2f dB\n", ft.tilt);
    printf("  merkez (centroid)  %6.0f Hz\n", ft.centroid);
    printf("  duzluk (flatness)  %6.3f\n", ft.flatness);
    printf("  zcr                %6.3f\n", ft.zcr);
    printf("  crest              %6.2f\n", ft.crest);
    printf("  rms                %6.1f dBFS\n", ft.rms);
    printf("  temel (f0)         %6.1f Hz\n", ft.f0);
    printf("  harmonik oran      %6.3f\n", ft.harmRatio);
    printf("  gitar bandi payi   %6.3f\n", ft.guitarShare);
    printf("  periyodiklik       %6.3f\n", ft.periodicity);
    printf("  gitara benzerlik   %6.3f\n", gtrLike);
    printf("  guven              %6.3f\n", bl.confidence);
    printf("  sertlik skoru      %6.3f\n", bl.dist);
    }

    printf("\n--- Tespit edilen ton ---\n");
    if(bl.n == 2)
        printf("  profil : %s (%%%d) + %s (%%%d)\n", PROFILES[bl.idx[0]].label,
               (int)(bl.w[0]*100+0.5), PROFILES[bl.idx[1]].label, (int)(bl.w[1]*100+0.5));
    else
        printf("  profil : %s\n", p->label);
    printf("  amfi   : %s  (gain %.2f)\n", p->amp, p->gain);
    printf("  kabin  : %s\n", useIR ? p->cabIR : p->cab);
    if(p->drive) printf("  drive  : %s (%.2f)\n", p->drive, p->driveAmt);
    printf("  EQ     : bass %.2f  mid %.2f  treble %.2f  presence %.2f\n", bass, mid, treble, pres);
    printf("  cihaz  : %s (device %d, %d yol, %d snapshot)\n", dev->label, dev->deviceId, dev->paths, dev->snapshots);
    if(noGuitar)
        printf("  UYARI  : bu kayitta belirgin gitar yok (benzerlik %.2f, guven %.2f).\n"
               "           Preset yine de yazildi ama referans ton olarak bakilmali.\n", gtrLike, bl.confidence);

    char autoName[256], safeName[256];
    if(!name){ snprintf(autoName, sizeof autoName, "TONX %s", p->label); name = autoName; }
    char nameUtf[1200];
    local_to_utf8(name, nameUtf, sizeof nameUtf);
    json_escape(nameUtf, safeName, sizeof safeName);

    /* Cikti klasoru (-outdir): yoksa (alt klasorleriyle) olusturulur ve butun
     * cikti dosyalari (preset, gitar izi, rapor, JSON) bu klasore yazilir. */
    char odir[1024] = "";
    if(outDir && outDir[0]){
        snprintf(odir, sizeof odir, "%s", outDir);
        size_t ol = strlen(odir);
        while(ol > 1 && (odir[ol-1]=='\\' || odir[ol-1]=='/')) odir[--ol] = 0;
        if(!make_dirs(odir)){
            fprintf(stderr, "HATA: cikti klasoru olusturulamadi: %s\n", odir);
            return 1;
        }
        printf("Cikti klasoru: %s\n", odir);
    }
    static char fixedOut[1600], fixedStem[1600], fixedSheet[1600], fixedJson[1600];
    if(odir[0]){
        if(stemPath){ snprintf(fixedStem, sizeof fixedStem, "%s\\%s", odir, leaf_of(stemPath)); stemPath = fixedStem; }
        if(sheetPath){ snprintf(fixedSheet, sizeof fixedSheet, "%s\\%s", odir, leaf_of(sheetPath)); sheetPath = fixedSheet; }
        if(jsonPath){ snprintf(fixedJson, sizeof fixedJson, "%s\\%s", odir, leaf_of(jsonPath)); jsonPath = fixedJson; }
    }

    char autoOut[1600];
    if(!out){
        char src[1200];
        snprintf(src, sizeof src, "%s", in);
        char *dot = strrchr(src, '.');
        if(dot && !strchr(dot,'/') && !strchr(dot,'\\')) *dot = 0;
        if(odir[0]) snprintf(autoOut, sizeof autoOut, "%s\\%s.hlx", odir, leaf_of(src));
        else        snprintf(autoOut, sizeof autoOut, "%s.hlx", src);
        out = autoOut;
    } else if(odir[0]){
        snprintf(fixedOut, sizeof fixedOut, "%s\\%s", odir, leaf_of(out));
        out = fixedOut;
    }
    char snapNames[8][48];
    int snapCount = 0;
    {
        char tmp[96];
        snprintf(tmp, sizeof tmp, "%s", p->label);
        char *sl = strstr(tmp, " / ");
        const char *shortP = sl ? sl + 3 : tmp;
        if(noGuitar) snprintf(snapNames[snapCount++], 48, "REFERANS");
        else         snprintf(snapNames[snapCount++], 48, "TAM TON");
        snprintf(snapNames[snapCount++], 48, "RITIM");
        snprintf(snapNames[snapCount++], 48, "SOLO");
        if(noGuitar) snprintf(snapNames[snapCount++], 48, "GITARSIZ");
        else         snprintf(snapNames[snapCount++], 48, "%s DUZ", shortP);
        if(snapCount > dev->snapshots) snapCount = dev->snapshots;
    }
    static char pluginOut[1700];
    pluginOut[0] = 0;
    if(pluginDev){
        /* cikti: <out> .xml uzantili (.hlx verildiyse uzanti degisir) */
        snprintf(pluginOut, sizeof pluginOut, "%s", out);
        char *dt = strrchr(pluginOut, '.');
        char *sl = strrchr(pluginOut, '\\'); if(!sl) sl = strrchr(pluginOut, '/');
        if(dt && (!sl || dt > sl)) *dt = 0;
        strncat(pluginOut, ".xml", sizeof pluginOut - strlen(pluginOut) - 1);
        if(!ndsp_write(pluginKey, p, bass, mid, treble, pres, name, pluginOut)) return 3;
        out = pluginOut;
    } else {
        if(!write_hlx(out, safeName, p, useIR, dev, bass, mid, treble, pres,
                      snapNames, snapCount, 0)) return 3;
        if(!json_check(out)) return 4;
        if(pluginKey && *pluginKey){
            char src2[1200]; snprintf(src2, sizeof src2, "%s", out);
            char *dot2 = strrchr(src2, '.'); if(dot2) *dot2 = 0;
            snprintf(pluginOut, sizeof pluginOut, "%s_%s.xml", src2, pluginKey);
            if(ndsp_write(pluginKey, p, bass, mid, treble, pres, name, pluginOut))
                printf("Eklenti preseti (%s): %s\n", pluginKey, pluginOut);
            else pluginOut[0] = 0;
        }
    }
    printf("\nYazildi: %s\n", out);
    printf("Preset adi: %s\n", safeName);

    if(stemPath && stem){
        if(wav_write16(stemPath, stem, stemN, 44100)) printf("Gitar izi: %s\n", stemPath);
        free(stem);
    }

    if(sheetPath){
        FILE *sf = fopen(sheetPath, "w");
        if(sf){
            fprintf(sf,"Toanest (TONX v" TONX_VER ") - Gitar Ton Raporu\n");
            fprintf(sf,"================================\n\n");
            fprintf(sf,"Kaynak dosya  : %s\n", in);
            fprintf(sf,"Preset dosyasi: %s\n", out);
            fprintf(sf,"Hedef cihaz   : %s\n", dev->label);
            fprintf(sf,"Preset adi    : %s\n\n", safeName);
            fprintf(sf,"1) Tespit edilen ton\n");
            fprintf(sf,"   Profil : %s\n", p->label);
            if(bl.n == 2)
                fprintf(sf,"            (%s %%%.0f + %s %%%.0f)\n", PROFILES[bl.idx[0]].label,
                        bl.w[0]*100, PROFILES[bl.idx[1]].label, bl.w[1]*100);
            fprintf(sf,"   Amfi   : %s\n", p->amp);
            fprintf(sf,"   Kabin  : %s\n", useIR ? p->cabIR : p->cab);
            if(p->drive) fprintf(sf,"   Drive  : %s\n", p->drive);
            fprintf(sf,"   Ayarlar: gain %.2f | bass %.2f | mid %.2f | treble %.2f | presence %.2f\n", 
                    p->gain, bass, mid, treble, pres);
            fprintf(sf,"   Guven  : %%%.0f (gitara benzerlik %.2f, periyodiklik %.2f)\n",
                    bl.confidence*100, gtrLike, ft.periodicity);
            if(noGuitar)
                fprintf(sf,"   NOT    : Bu kayitta belirgin gitar yok. Preset referans olarak\n"
                           "            yazildi; gercek gitar kaydiyla tekrar analiz onerilir.\n");
            fprintf(sf,"\n");
            if(songMode) fprintf(sf,"2) Kaynak\n   Sarki: %s\n   %s\n\n", songQ,
                songLevel ? srec.note : "Veritabaninda yok; internet ipuclari/varsayilan rock profili kullanildi.");
            if(!songMode){
            fprintf(sf,"2) Analiz ozeti\n");
            fprintf(sf,"   Analiz edilen sure: %.1f sn (%d cerceve)\n", ft.secAnalyzed, ft.frames);
            fprintf(sf,"   Kanallar          : %s\n", ft.usedSide ? "yan (L-R) - vokal elendi" : "mono/orta");
            fprintf(sf,"   Spektral merkez   : %.0f Hz\n", ft.centroid);
            fprintf(sf,"   Bant egrisi       : ");
            for(int b=0;b<NBANDS;b++) fprintf(sf,"%s %+.1f dB  ", BAND_N[b], ft.band[b]);
            fprintf(sf,"\n   Sertlik skoru     : %.2f\n", bl.dist);
            fprintf(sf,"   Temel frekans     : %.1f Hz\n\n", ft.f0);
            }
            fprintf(sf,"3) Kullanim\n");
            fprintf(sf,"   1. %s dosyasini HX Edit ile acin (File > Open).\n", out);
            fprintf(sf,"   2. Preseti cihazinizdaki bos bir yuvaya kaydedin.\n");
            fprintf(sf,"   3. Snapshot 1 = tam ton, 2 = ritim, 3 = solo.\n\n");
            fprintf(sf,"Not: Ton cikarimi spektral analizle yapilan bir tahmindir; son ayar\n");
            fprintf(sf,"kendi gitariniz ve calma tarziniza gore yapilmalidir.\n");
            fclose(sf);
            printf("Rapor: %s\n", sheetPath);
        }
    }

    if(jsonPath){
        /* yollarda ters bolu isareti JSON'da kacis gerektirir */
        char jIn[1200], jOut[1200], jStem[1200], jSheet[1200];
        char tU[1600];
        local_to_utf8(in, tU, sizeof tU); json_escape_path(tU, jIn, sizeof jIn);
        local_to_utf8(out, tU, sizeof tU); json_escape_path(tU, jOut, sizeof jOut);
        if(stemPath){ local_to_utf8(stemPath, tU, sizeof tU); json_escape_path(tU, jStem, sizeof jStem); }
        if(sheetPath){ local_to_utf8(sheetPath, tU, sizeof tU); json_escape_path(tU, jSheet, sizeof jSheet); }
        FILE *jf = fopen(jsonPath, "w");
        if(jf){
            fprintf(jf, "{\n");
            fprintf(jf, "  \"ok\": true,\n");
            fprintf(jf, "  \"tonx\": \"" TONX_VER "\",\n");
            fprintf(jf, "  \"input\": \"%s\",\n", jIn);
            fprintf(jf, "  \"songMode\": %s, \"songMatch\": %d, \"songNote\": \"%s\",\n", songMode ? "true" : "false", songLevel, songLevel ? srec.note : "");
            fprintf(jf, "  \"preset\": \"%s\",\n", jOut);
            fprintf(jf, "  \"presetName\": \"%s\",\n", safeName);
            if(pluginOut[0]){ char tp[1700], jp[1700]; local_to_utf8(pluginOut, tp, sizeof tp); json_escape_path(tp, jp, sizeof jp);
                fprintf(jf, "  \"pluginPreset\": \"%s\",\n", jp); }
            if(stemPath && stem) fprintf(jf, "  \"stem\": \"%s\",\n", jStem);
            if(sheetPath) fprintf(jf, "  \"sheet\": \"%s\",\n", jSheet);
            fprintf(jf, "  \"device\": { \"label\": \"%s\", \"id\": %d, \"paths\": %d, \"snapshots\": %d },\n",
                    dev->label, dev->deviceId, dev->paths, dev->snapshots);
            fprintf(jf, "  \"tone\": {\n");
            fprintf(jf, "    \"profile\": \"%s\",\n", p->label);
            if(bl.n == 2)
                fprintf(jf, "    \"blend\": [ { \"name\": \"%s\", \"weight\": %.3f }, { \"name\": \"%s\", \"weight\": %.3f } ],\n",
                        PROFILES[bl.idx[0]].label, bl.w[0], PROFILES[bl.idx[1]].label, bl.w[1]);
            else
                fprintf(jf, "    \"blend\": [ { \"name\": \"%s\", \"weight\": 1.000 } ],\n", p->label);
            fprintf(jf, "    \"amp\": \"%s\",\n", p->amp);
            fprintf(jf, "    \"cab\": \"%s\",\n", useIR ? p->cabIR : p->cab);
            fprintf(jf, "    \"drive\": \"%s\",\n", p->drive ? p->drive : "");
            fprintf(jf, "    \"gain\": %.3f, \"bass\": %.3f, \"mid\": %.3f, \"treble\": %.3f, \"presence\": %.3f,\n",
                    p->gain, bass, mid, treble, pres);
            fprintf(jf, "    \"driveAmt\": %.3f,\n", p->driveAmt);
            fprintf(jf, "    \"reference\": { \"found\": %s, \"gain\": %.3f, \"agreement\": %.2f, \"sources\": %d },\n",
                    ft.refFound ? "true" : "false", ft.refGain, ft.refConf, ft.refCount);
            fprintf(jf, "    \"confidence\": %.3f, \"mixConfidence\": %.3f, \"guitarLikeness\": %.3f,\n",
                    bl.confidence, ft.mixConf, gtrLike);
            fprintf(jf, "    \"confidence\": %.3f, \"guitarLike\": %.3f, \"noGuitar\": %s\n",
                    bl.confidence, gtrLike, noGuitar ? "true" : "false");
            fprintf(jf, "  },\n");
            fprintf(jf, "  \"features\": {\n");
            fprintf(jf, "    \"bands\": { ");
            for(int b=0;b<NBANDS;b++) fprintf(jf, "\"%s\": %.2f%s", BAND_N[b], ft.band[b], (b<NBANDS-1)?", ":" ");
            fprintf(jf, "},\n");
            fprintf(jf, "    \"centroid\": %.0f, \"tilt\": %.2f, \"flatness\": %.4f, \"zcr\": %.4f,\n",
                    ft.centroid, ft.tilt, ft.flatness, ft.zcr);
            fprintf(jf, "    \"crest\": %.3f, \"rms\": %.2f, \"f0\": %.1f, \"harmRatio\": %.3f,\n",
                    ft.crest, ft.rms, ft.f0, ft.harmRatio);
            fprintf(jf, "    \"guitarShare\": %.3f, \"periodicity\": %.3f, \"dist\": %.3f,\n",
                    ft.guitarShare, ft.periodicity, bl.dist);
            fprintf(jf, "    \"frames\": %d, \"secAnalyzed\": %.2f, \"usedSide\": %s,\n",
                    ft.frames, ft.secAnalyzed, ft.usedSide ? "true" : "false");
            fprintf(jf, "    \"usedRatio\": %.3f\n", usedRatio);
            fprintf(jf, "  }\n");
            fprintf(jf, "}\n");
            fclose(jf);
            printf("JSON: %s\n", jsonPath);
        }
    }

    if(csv){
        printf("\n--- CSV ---\n");
        printf("alan,deger\n");
        for(int b=0;b<NBANDS;b++) printf("%s,%.2f\n", BAND_N[b], ft.band[b]);
        printf("centroid,%.0f\nflatness,%.3f\nzcr,%.3f\ncrest,%.2f\nrms,%.1f\nf0,%.1f\nharmRatio,%.3f\nguitarShare,%.3f\ndist,%.3f\n",
               ft.centroid, ft.flatness, ft.zcr, ft.crest, ft.rms, ft.f0, ft.harmRatio, ft.guitarShare, bl.dist);
        printf("profile,%s\namp,%s\ngain,%.3f\nbass,%.3f\nmid,%.3f\ntreble,%.3f\npresence,%.3f\n",
               p->label, p->amp, p->gain, bass, mid, treble, pres);
    }
    return 0;
}
