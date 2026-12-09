// =====================================================================
//  benchmark.cpp — Parallel Password Cracking (crypt(3) DES, OpenMP)
//  All-in-one benchmark covering every experiment required by the rubric:
//    - brute-force (reduced keyspace) AND dictionary (RockYou) modes
//    - multiple input sizes (suffix length)
//    - thread sweep {1,2,4,8,16}
//    - statistics: mean, std, min, max over >=5 measured runs (+warm-up)
//    - scheduling via OMP_SCHEDULE (static / dynamic,chunk / guided)
//    - memory layout SoA vs AoS (argv)
//    - vectorization SIMD on/off (compile-time -DNO_SIMD)
//    - correctness: every run validated vs the sequential reference
//    - CSV output for plotting (PWCRACK_CSV=1)
//
//  Build : g++ -O3 -fopenmp -march=native -std=c++17 benchmark.cpp -lcrypt -o benchmark
//          (add -DNO_SIMD for the no-vectorization variant)
//  Usage : ./benchmark brute <suffix_len> <targets> <layout>
//          ./benchmark dict  <wordlist>    <targets> <layout> [replicate]
//  Env   : OMP_SCHEDULE=static|dynamic,1024|guided   PWCRACK_CSV=1
// =====================================================================
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <crypt.h>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>
#include <random>
#include <fstream>
#include <omp.h>

static const char ALPHABET[] =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789./";
static const int  ALPHABET_LEN = 64;
static const int  PASSWORD_LEN = 8;
static const char SALT[]       = "aB";
static const char PREFIX_POOL[] = "Fir3nz3X";   // up to 8 known-prefix chars

static const int  WARMUP_RUNS   = 2;            // discarded
static const int  MEASURED_RUNS = 5;            // averaged (>=5 as required)
static const int  THREAD_CONFIGS[] = {1, 2, 4, 8, 16};
static const int  NUM_CONFIGS   = sizeof(THREAD_CONFIGS)/sizeof(int);

#ifdef NO_SIMD
static const char* SIMD_MODE = "off";
#else
static const char* SIMD_MODE = "on";
#endif

static int g_suffix_len = 4;
static int g_prefix_len = 4;

static inline uint64_t suffix_space() {
    uint64_t t = 1; for (int i=0;i<g_suffix_len;++i) t*=(uint64_t)ALPHABET_LEN; return t;
}
static inline void make_candidate(uint64_t idx, const char* prefix, char* out) {
    for (int i = PASSWORD_LEN-1; i>=0; --i) {
        if (i >= g_prefix_len) { out[i]=ALPHABET[idx%ALPHABET_LEN]; idx/=ALPHABET_LEN; }
        else                   { out[i]=prefix[i]; }
    }
    out[PASSWORD_LEN]='\0';
}

struct Packed { uint64_t lo, hi; };
static inline Packed pack_hash(const char* h) {
    Packed p; p.lo=0; p.hi=0; std::memcpy(&p.lo,h,8); std::memcpy(&p.hi,h+8,5); return p;
}
struct Hash2 { uint64_t lo, hi; };

struct Targets {
    std::vector<uint64_t> lo, hi;     // SoA
    std::vector<Hash2>    aos;        // AoS
    std::vector<std::string> plain;
    std::string prefix;
};

// ---- builders --------------------------------------------------------
static Targets build_brute(int M, unsigned seed) {
    Targets tg; tg.prefix.assign(PREFIX_POOL, g_prefix_len);
    tg.lo.resize(M); tg.hi.resize(M); tg.aos.resize(M); tg.plain.resize(M);
    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<uint64_t> dist(0, suffix_space()-1);
    struct crypt_data cd; std::memset(&cd,0,sizeof cd); char pw[PASSWORD_LEN+1];
    for (int t=0;t<M;++t){
        make_candidate(dist(rng), tg.prefix.c_str(), pw);
        Packed p = pack_hash(crypt_r(pw,SALT,&cd));
        tg.lo[t]=p.lo; tg.hi[t]=p.hi; tg.aos[t]={p.lo,p.hi}; tg.plain[t]=pw;
    }
    return tg;
}
static std::vector<std::string> load_wordlist(const char* path, int replicate) {
    std::vector<std::string> base; std::ifstream in(path);
    if(!in){ fprintf(stderr,"ERROR: cannot open '%s'\n",path); exit(1);}
    std::string line;
    while(std::getline(in,line)){
        while(!line.empty()&&(line.back()=='\n'||line.back()=='\r')) line.pop_back();
        if(line.empty()) continue;
        if((int)line.size()>PASSWORD_LEN) line.resize(PASSWORD_LEN);
        base.push_back(line);
    }
    if(base.empty()){ fprintf(stderr,"ERROR: empty wordlist\n"); exit(1);}
    if(replicate<=1) return base;
    std::vector<std::string> w; w.reserve(base.size()*replicate);
    for(int r=0;r<replicate;++r) w.insert(w.end(),base.begin(),base.end());
    return w;
}
static Targets build_dict(const std::vector<std::string>& words, int M, unsigned seed) {
    Targets tg;
    std::mt19937_64 rng(seed);
    std::vector<size_t> idx(words.size()); for(size_t i=0;i<idx.size();++i) idx[i]=i;
    std::shuffle(idx.begin(), idx.end(), rng);
    // Pick M targets with DISTINCT plaintexts (robust to duplicate wordlist entries).
    std::vector<std::string> chosen;
    for(size_t k=0;k<idx.size() && (int)chosen.size()<M;++k){
        const std::string& w = words[idx[k]];
        if(std::find(chosen.begin(),chosen.end(),w)==chosen.end()) chosen.push_back(w);
    }
    M = (int)chosen.size();
    tg.lo.resize(M); tg.hi.resize(M); tg.aos.resize(M); tg.plain.resize(M);
    struct crypt_data cd; std::memset(&cd,0,sizeof cd);
    for(int t=0;t<M;++t){
        Packed p = pack_hash(crypt_r(chosen[t].c_str(),SALT,&cd));
        tg.lo[t]=p.lo; tg.hi[t]=p.hi; tg.aos[t]={p.lo,p.hi}; tg.plain[t]=chosen[t];
    }
    return tg;
}

// ---- kernels ---------------------------------------------------------
static long long sequential(const Targets& tg, uint64_t total,
                            const std::vector<std::string>* dict,
                            std::vector<uint64_t>& found) {
    const int M=(int)tg.lo.size(); const char* prefix=tg.prefix.c_str();
    long long m=0; struct crypt_data cd; std::memset(&cd,0,sizeof cd); char pw[PASSWORD_LEN+1];
    for(long long i=0;i<(long long)total;++i){
        const char* key; if(dict) key=(*dict)[i].c_str(); else { make_candidate(i,prefix,pw); key=pw; }
        Packed p=pack_hash(crypt_r(key,SALT,&cd));
        for(int t=0;t<M;++t) if(p.lo==tg.lo[t]&&p.hi==tg.hi[t]){ if(found[t]==UINT64_MAX) found[t]=(uint64_t)i; ++m; }
    }
    return m;
}
static void par_soa(const Targets& tg, uint64_t total, const std::vector<std::string>* dict,
                    std::vector<uint64_t>& found, std::vector<crypt_data>& cdbuf) {
    const int M=(int)tg.lo.size(); const char* prefix=tg.prefix.c_str();
    const uint64_t* TLO=tg.lo.data(); const uint64_t* THI=tg.hi.data();
    #pragma omp parallel
    {
        struct crypt_data* cd=&cdbuf[omp_get_thread_num()]; char pw[PASSWORD_LEN+1];
        #pragma omp for schedule(runtime)
        for(long long i=0;i<(long long)total;++i){
            const char* key; if(dict) key=(*dict)[i].c_str(); else { make_candidate(i,prefix,pw); key=pw; }
            Packed p=pack_hash(crypt_r(key,SALT,cd));
            int hit=-1;
#ifndef NO_SIMD
            #pragma omp simd reduction(max:hit)
#endif
            for(int t=0;t<M;++t){ int mt=(p.lo==TLO[t])&(p.hi==THI[t]); int c=mt?t:-1; hit=c>hit?c:hit; }
            if(hit>=0){
                #pragma omp critical
                { if((uint64_t)i<found[hit]) found[hit]=(uint64_t)i; }
            }
        }
    }
}
static void par_aos(const Targets& tg, uint64_t total, const std::vector<std::string>* dict,
                    std::vector<uint64_t>& found, std::vector<crypt_data>& cdbuf) {
    const int M=(int)tg.aos.size(); const char* prefix=tg.prefix.c_str();
    const Hash2* T=tg.aos.data();
    #pragma omp parallel
    {
        struct crypt_data* cd=&cdbuf[omp_get_thread_num()]; char pw[PASSWORD_LEN+1];
        #pragma omp for schedule(runtime)
        for(long long i=0;i<(long long)total;++i){
            const char* key; if(dict) key=(*dict)[i].c_str(); else { make_candidate(i,prefix,pw); key=pw; }
            Packed p=pack_hash(crypt_r(key,SALT,cd));
            int hit=-1;
#ifndef NO_SIMD
            #pragma omp simd reduction(max:hit)
#endif
            for(int t=0;t<M;++t){ int mt=(p.lo==T[t].lo)&(p.hi==T[t].hi); int c=mt?t:-1; hit=c>hit?c:hit; }
            if(hit>=0){
                #pragma omp critical
                { if((uint64_t)i<found[hit]) found[hit]=(uint64_t)i; }
            }
        }
    }
}

// ---- helpers ---------------------------------------------------------
static uint64_t checksum(const std::vector<uint64_t>& v){ uint64_t c=0; for(uint64_t x:v) c^=(x+0x9E3779B97F4A7C15ULL); return c; }
static bool equal_vec(const std::vector<uint64_t>& a,const std::vector<uint64_t>& b){ if(a.size()!=b.size())return false; for(size_t i=0;i<a.size();++i) if(a[i]!=b[i])return false; return true; }
struct Stat{ double mean,sd,mn,mx; };
static Stat stat_of(const std::vector<double>& v){ Stat s; s.mn=s.mx=v[0]; double sum=0; for(double x:v){sum+=x; s.mn=std::min(s.mn,x); s.mx=std::max(s.mx,x);} s.mean=sum/v.size(); double a=0; for(double x:v) a+=(x-s.mean)*(x-s.mean); s.sd=v.size()>1?std::sqrt(a/(v.size()-1)):0; return s; }

int main(int argc, char** argv){
    std::string mode = (argc>1)? argv[1] : "brute";
    bool dictmode = (mode=="dict");
    int M; std::string layout; uint64_t total;
    std::vector<std::string> words; const std::vector<std::string>* dict=nullptr;

    if(dictmode){
        if(argc<3){ fprintf(stderr,"usage: %s dict <wordlist> [targets] [layout] [replicate]\n",argv[0]); return 1; }
        M = (argc>3)?std::atoi(argv[3]):5; if(M<1)M=5;
        layout = (argc>4)?argv[4]:"soa";
        int rep = (argc>5)?std::atoi(argv[5]):1; if(rep<1)rep=1;
        words = load_wordlist(argv[2], rep); dict=&words; total=words.size();
    } else {
        g_suffix_len = (argc>2)?std::atoi(argv[2]):4;
        if(g_suffix_len<1||g_suffix_len>PASSWORD_LEN) g_suffix_len=4;
        g_prefix_len = PASSWORD_LEN - g_suffix_len;
        M = (argc>3)?std::atoi(argv[3]):8; if(M<1)M=8;
        layout = (argc>4)?argv[4]:"soa";
        total = suffix_space();
    }
    bool aos = (layout=="aos"||layout=="AoS"||layout=="AOS");
    const char* layname = aos?"aos":"soa";
    const char* sched = std::getenv("OMP_SCHEDULE"); if(!sched) sched="static(default)";
    bool csv = std::getenv("PWCRACK_CSV")!=nullptr;

    Targets tg = dictmode ? build_dict(words,M,987654321u) : build_brute(M,987654321u);
    M = (int)tg.lo.size();     // dict mode may return fewer (distinct) targets
    std::vector<uint64_t> ref(M,UINT64_MAX);
    sequential(tg,total,dict,ref); uint64_t refsum=checksum(ref);

    int maxth=1; for(int c=0;c<NUM_CONFIGS;++c) maxth=std::max(maxth,THREAD_CONFIGS[c]);
    std::vector<crypt_data> cdbuf(maxth); for(auto&c:cdbuf) std::memset(&c,0,sizeof c);

    auto run=[&](std::vector<uint64_t>& f){ if(aos) par_aos(tg,total,dict,f,cdbuf); else par_soa(tg,total,dict,f,cdbuf); };

    if(csv){
        printf("mode,size,targets,layout,schedule,simd,threads,mean_s,std_s,min_s,max_s,speedup,efficiency,valid\n");
    } else {
        printf("=== Password Cracking benchmark ===\n");
        printf("mode=%s size=%llu targets=%d layout=%s schedule=%s simd=%s maxHW=%d\n\n",
               mode.c_str(),(unsigned long long)total,M,layname,sched,SIMD_MODE,omp_get_max_threads());
        printf("%-8s %-11s %-10s %-10s %-10s %-9s %-11s %-6s\n",
               "Threads","Mean[s]","Std","Min","Max","Speedup","Efficiency","Valid");
        printf("--------------------------------------------------------------------------------\n");
    }

    double base=0;
    for(int c=0;c<NUM_CONFIGS;++c){
        int nt=THREAD_CONFIGS[c]; omp_set_num_threads(nt); bool ok=true;
        for(int w=0;w<WARMUP_RUNS;++w){ std::vector<uint64_t> f(M,UINT64_MAX); run(f); }
        std::vector<double> ts;
        for(int m=0;m<MEASURED_RUNS;++m){
            std::vector<uint64_t> f(M,UINT64_MAX);
            double t0=omp_get_wtime(); run(f); double t1=omp_get_wtime();
            ts.push_back(t1-t0);
            if(!equal_vec(f,ref)||checksum(f)!=refsum) ok=false;
        }
        Stat s=stat_of(ts); if(c==0) base=s.mean;
        double sp=base/s.mean, ef=sp/nt;
        if(csv){
            printf("%s,%llu,%d,%s,\"%s\",%s,%d,%.6f,%.6f,%.6f,%.6f,%.4f,%.4f,%s\n",
                   mode.c_str(),(unsigned long long)total,M,layname,sched,SIMD_MODE,nt,
                   s.mean,s.sd,s.mn,s.mx,sp,ef,ok?"PASS":"FAIL");
        } else {
            char eff[16]; snprintf(eff,sizeof eff,"%.1f%%",ef*100);
            printf("%-8d %-11.4f %-10.4f %-10.4f %-10.4f %-9.2f %-11s %-6s\n",
                   nt,s.mean,s.sd,s.mn,s.mx,sp,eff,ok?"PASS":"FAIL");
        }
    }
    return 0;
}
