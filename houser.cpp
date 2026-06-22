/*
The Houser Server — C++ Edition
Blindado, otimizado, fiel ao houser_2_.pyw
Build: rode build.bat
*/
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define CPPHTTPLIB_OPENSSL_SUPPORT 0
#include <windows.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shlobj.h>
#include <wininet.h>
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "wininet.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>
#include "httplib.h"
#include "json.hpp"
#include "mini/ini.h"

namespace fs = std::filesystem;
using json   = nlohmann::json;

#define IDI_APPICON 1

// ─── Conversões de Unicode (UTF-8 <-> UTF-16) ────────────────────────────────
static std::string w2u(const std::wstring& w){
    if(w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8,0,w.data(),(int)w.size(),nullptr,0,nullptr,nullptr);
    std::string s(n,0);
    WideCharToMultiByte(CP_UTF8,0,w.data(),(int)w.size(),s.data(),n,nullptr,nullptr);
    return s;
}

static std::wstring u2w(const std::string& s){
    if(s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),nullptr,0);
    std::wstring w(n,0);
    MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),w.data(),n);
    return w;
}

// Helper para C++20: converte std::u8string para std::string
static std::string u8str(const std::u8string& u8) {
    if(u8.empty()) return {};
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

// ─── Utilitários de URL ──────────────────────────────────────────────────────
static std::string url_encode(const std::string & s){
    std::ostringstream o;
    for(unsigned char c : s){
        if(isalnum(c)||c=='-'||c=='_'||c=='.'||c=='~') o << c;
        else o << '%' << std::uppercase << std::hex << std::setw(2) << std::setfill('0') << (int)c;
    }
    return o.str();
}

static std::string url_decode_path(const std::string & s){
    std::string r; r.reserve(s.size());
    for(size_t i=0;i<s.size();++i){
        if(s[i]=='%' && i+2<s.size() &&
           isxdigit((unsigned char)s[i+1]) &&
           isxdigit((unsigned char)s[i+2])){
            int v=0;
            std::istringstream ss(s.substr(i+1,2));
            ss >> std::hex >> v; r+=(char)v; i+=2;
        } else {
            r+=s[i];
        }
    }
    return r;
}

static std::string url_decode(const std::string & s){
    std::string r = url_decode_path(s);
    std::replace(r.begin(), r.end(), '+', ' ');
    return r;
}

static std::string encode_path_segments(const std::string& decoded_path) {
    std::string result;
    std::string p = decoded_path;
    std::replace(p.begin(), p.end(), '\\', '/');
    std::istringstream ss(p);
    std::string seg;
    while(std::getline(ss, seg, '/')) {
        if(seg.empty()) continue;
        result += "/" + url_encode(seg);
    }
    return result;
}

static std::string html_esc(const std::string & s){
    std::string r; r.reserve(s.size()+16);
    for(char c:s) switch(c){
        case '&': r+="&amp;"; break;
        case '<': r+="&lt;";  break;
        case '>': r+="&gt;";  break;
        case '"': r+="&quot;";break;
        default:  r+=c;
    }
    return r;
}

static std::string fmt_sz(uintmax_t sz){
    const char* u[]={"B", "KB", "MB", "GB", "TB"};
    double d=(double)sz; int i=0;
    while(d>=1024 && i<4){d/=1024;++i;}
    char b[32]; snprintf(b,sizeof(b), "%.1f %s",d,u[i]); return b;
}

static std::map<std::string,std::string> parse_qs(const std::string & q){
    std::map<std::string,std::string> m;
    std::istringstream ss(q); std::string tok;
    while(std::getline(ss,tok,'&')){
        auto p=tok.find('=');
        if(p!=std::string::npos)
        m[url_decode(tok.substr(0,p))]=url_decode(tok.substr(p+1));
    }
    return m;
}

static bool ct_eq(const std::string& a, const std::string& b){
    if(a.size()!=b.size()) return false;
    unsigned char d=0;
    for(size_t i=0;i<a.size();++i) d|=(unsigned char)a[i]^(unsigned char)b[i];
    return d==0;
}

// ─── Path traversal guard ─────────────────────────────────────────────────────
static std::string safe_join(const std::string & base, const std::string & rel){
    fs::path b = fs::path(u2w(base)).lexically_normal();
    std::string r2 = rel;
    while(!r2.empty() && (r2[0]=='/'||r2[0]=='\\'||r2[0]==':')) r2.erase(0,1);
    fs::path r = (b / fs::path(u2w(r2))).lexically_normal();
    
    std::wstring wbs = b.wstring();
    std::wstring wrs = r.wstring();
    if(!wbs.empty() && wbs.back()!=L'\\') wbs+=L'\\';
    if(wrs==b.wstring()) return w2u(b.wstring());
    if(wrs.rfind(wbs,0)==0) return w2u(wrs);
    return w2u(b.wstring()); 
}

static bool is_child_of(const std::string & base, const std::string & path){
    fs::path b=fs::path(u2w(base)).lexically_normal();
    fs::path p=fs::path(u2w(path)).lexically_normal();
    std::wstring wbs=b.wstring();
    std::wstring wps=p.wstring();
    if(!wbs.empty() && wbs.back()!=L'\\') wbs+=L'\\';
    return wps==b.wstring()||wps.rfind(wbs,0)==0;
}

static bool is_win_reserved(const std::string & filename){
    static const std::set<std::string> R={
        "con", "prn", "aux", "nul",
        "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
        "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"
    };
    std::string base=filename;
    auto sl=base.rfind('/'); if(sl!=std::string::npos) base=base.substr(sl+1);
    auto dot=base.find('.'); if(dot!=std::string::npos) base=base.substr(0,dot);
    std::transform(base.begin(),base.end(),base.begin(),::tolower);
    return R.count(base)>0;
}

// ─── SHA-256 puro ────────────────────────────────────────────────────────────
static std::string sha256(const std::string & in){
    uint32_t h0=0x6a09e667,h1=0xbb67ae85,h2=0x3c6ef372,h3=0xa54ff53a;
    uint32_t h4=0x510e527f,h5=0x9b05688c,h6=0x1f83d9ab,h7=0x5be0cd19;
    static const uint32_t k[]={
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    std::vector<uint8_t> msg(in.begin(),in.end());
    uint64_t bl=msg.size()*8; msg.push_back(0x80);
    while(msg.size()%64!=56) msg.push_back(0);
    for(int i=7;i>=0;--i) msg.push_back((uint8_t)(bl>>(i*8)));
    for(size_t ck=0;ck<msg.size();ck+=64){
        uint32_t w[64];
        for(int i=0;i<16;++i)
        w[i]=((uint32_t)msg[ck+i*4]<<24)|((uint32_t)msg[ck+i*4+1]<<16)|
        ((uint32_t)msg[ck+i*4+2]<<8)|msg[ck+i*4+3];
        for(int i=16;i<64;++i){
            uint32_t s0=(_rotr(w[i-15],7))^(_rotr(w[i-15],18))^(w[i-15]>>3);
            uint32_t s1=(_rotr(w[i-2],17))^(_rotr(w[i-2],19))^(w[i-2]>>10);
            w[i]=w[i-16]+s0+w[i-7]+s1;
        }
        uint32_t a=h0,b=h1,c=h2,d=h3,e=h4,f=h5,g=h6,h=h7;
        for(int i=0;i<64;++i){
            uint32_t S1=(_rotr(e,6))^(_rotr(e,11))^(_rotr(e,25));
            uint32_t ch=(e&f)^((~e)&g);
            uint32_t t1=h+S1+ch+k[i]+w[i];
            uint32_t S0=(_rotr(a,2))^(_rotr(a,13))^(_rotr(a,22));
            uint32_t maj=(a&b)^(a&c)^(b&c);
            uint32_t t2=S0+maj;
            h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
        }
        h0+=a;h1+=b;h2+=c;h3+=d;h4+=e;h5+=f;h6+=g;h7+=h;
    }
    char buf[65];
    snprintf(buf,sizeof(buf), "%08x%08x%08x%08x%08x%08x%08x%08x",h0,h1,h2,h3,h4,h5,h6,h7);
    return buf;
}

// ─── Config ───────────────────────────────────────────────────────────────────
struct Config {
    std::map<std::string,std::string> pastas;
    std::map<std::string,bool>        uploads;
    std::map<std::string,std::string> senhas;
    std::string porta="27015";
    std::string padrao;
    mutable std::mutex mtx;
    
    void load(const std::string & f="config.ini"){
        std::lock_guard<std::mutex> lk(mtx);
        mINI::INIFile ini(f); mINI::INIStructure s;
        pastas.clear(); uploads.clear(); senhas.clear();
        if(!ini.read(s)){
            pastas["Principal"]="C:\\"; _save(f,s); return;
        }
        if(s.has("PASTAS"))  for(auto &[k,v]:s["PASTAS"]) pastas[k]=v;
        if(s.has("UPLOADS")) for(auto &[k,v]:s["UPLOADS"]) uploads[k]=(v=="True");
        if(s.has("SENHAS"))  for(auto &[k,v]:s["SENHAS"]) senhas[k]=v;
        if(s.has("REDE"))    porta=s["REDE"].get("porta");
        if(s.has("PADRAO"))  padrao=s["PADRAO"].get("item");
        if(pastas.empty()) pastas["Principal"]="C:\\";
        if(porta.empty())  porta="27015";
    }
    
    void save(const std::string & f="config.ini") const {
        std::lock_guard<std::mutex> lk(mtx);
        mINI::INIStructure s; _fill(s);
        mINI::INIFile ini(f); ini.write(s,true);
    }
private:
    void _fill(mINI::INIStructure & s) const {
        for(auto &[k,v]:pastas)  s["PASTAS"][k]=v;
        for(auto &[k,v]:uploads) s["UPLOADS"][k]=v?"True":"False";
        for(auto &[k,v]:senhas)  s["SENHAS"][k]=v;
        s["REDE"]["porta"]=porta;
        s["PADRAO"]["item"]=padrao;
    }
    void _save(const std::string & f, mINI::INIStructure & s) const {
        _fill(s); mINI::INIFile ini(f); ini.write(s,true);
    }
};
static Config g_cfg;

// ─── Conexões ativas ──────────────────────────────────────────────────────────
struct ConnInfo {
    std::string ip,acao,arquivo;
    int64_t bytes_feitos=0, bytes_total=0;
    double  speed_instant=0.0;
};
static std::mutex g_conn_mtx;
static std::unordered_map<std::thread::id,ConnInfo> g_conns;
static std::unordered_map<std::thread::id,std::pair<int64_t,double>> g_sprev;

static double now_s(){
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

static void conn_reg(const std::string & ip, const std::string & acao,
const std::string & arq="", int64_t tot=0){
    auto tid=std::this_thread::get_id();
    std::lock_guard<std::mutex> lk(g_conn_mtx);
    ConnInfo c; c.ip=ip; c.acao=acao; c.arquivo=arq; c.bytes_total=tot;
    g_conns[tid]=c; g_sprev[tid]={0,now_s()};
}

static void conn_bytes(int64_t done){
    auto tid=std::this_thread::get_id();
    std::lock_guard<std::mutex> lk(g_conn_mtx);
    auto it=g_conns.find(tid); if(it==g_conns.end()) return;
    double now=now_s(); auto &[pb,pt]=g_sprev[tid]; double dt=now-pt;
    if(dt>=0.2){
        double spd=(done-pb)/dt/1048576.0;
        it->second.speed_instant=std::max(spd,0.0);
        g_sprev[tid]={done,now};
    }
    it->second.bytes_feitos=done;
}

static void conn_arq(const std::string & n){
    auto tid=std::this_thread::get_id();
    std::lock_guard<std::mutex> lk(g_conn_mtx);
    auto it=g_conns.find(tid); if(it==g_conns.end()) return;
    it->second.arquivo=n; it->second.bytes_feitos=0;
    g_sprev[tid]={0,now_s()};
}

static void conn_rem(){
    auto tid=std::this_thread::get_id();
    std::lock_guard<std::mutex> lk(g_conn_mtx);
    g_conns.erase(tid); g_sprev.erase(tid);
}

static std::vector<ConnInfo> conn_snap(){
    std::lock_guard<std::mutex> lk(g_conn_mtx);
    std::vector<ConnInfo> v;
    for(auto &[k,c]:g_conns) v.push_back(c);
    return v;
}

// ─── Força bruta ──────────────────────────────────────────────────────────────
static std::mutex g_bf_mtx;
static std::unordered_map<std::string,std::deque<double>> g_falhas;
static constexpr int    BF_MAX=10;
static constexpr double BF_JAN=60.0, BF_BLK=300.0;
static constexpr size_t BF_MAX_IPS=10000;

static void bf_reg(const std::string & ip){
    std::lock_guard<std::mutex> lk(g_bf_mtx);
    if(g_falhas.size()>BF_MAX_IPS){
        double now=now_s();
        for(auto it=g_falhas.begin();it!=g_falhas.end();){
            while(!it->second.empty() && now-it->second.front()>=BF_BLK)
            it->second.pop_front();
            if(it->second.empty()) it=g_falhas.erase(it); else ++it;
        }
    }
    auto & d=g_falhas[ip]; double now=now_s();
    while(!d.empty() && now-d.front()>=BF_JAN) d.pop_front();
    d.push_back(now);
}

static bool bf_blk(const std::string & ip){
    std::lock_guard<std::mutex> lk(g_bf_mtx);
    auto it=g_falhas.find(ip); if(it==g_falhas.end()) return false;
    double now=now_s(); auto & d=it->second;
    while(!d.empty() && now-d.front()>=BF_BLK) d.pop_front();
    return (int)d.size()>=BF_MAX;
}

static std::string cookie_name(const std::string & user){
    return "hfs_" + sha256(user).substr(0,16);
}

static std::string get_ip(bool v6){
    const char* url=v6? "https://api64.ipify.org": "https://api.ipify.org";
    HINTERNET hi=InternetOpenA("HouserServer/1.0",INTERNET_OPEN_TYPE_DIRECT,
    nullptr,nullptr,0);
    if(!hi) return {};
    HINTERNET hu=InternetOpenUrlA(hi,url,nullptr,0,
    INTERNET_FLAG_RELOAD|INTERNET_FLAG_NO_CACHE_WRITE|INTERNET_FLAG_SECURE|
    INTERNET_FLAG_IGNORE_CERT_CN_INVALID|INTERNET_FLAG_IGNORE_CERT_DATE_INVALID,0);
    std::string r;
    if(hu){ char buf[128]={}; DWORD rd=0;
    if(InternetReadFile(hu,buf,127,&rd) && rd>0) r=std::string(buf,rd);
    InternetCloseHandle(hu); }
    InternetCloseHandle(hi);
    while(!r.empty() && (r.back()=='\n'||r.back()=='\r'||r.back()==' ')) r.pop_back();
    return r;
}

static std::string g_v4, g_v6, g_porta="27015";

// ─── Senha / cookie ───────────────────────────────────────────────────────────
static bool check_senha(const httplib::Request & req, const std::string & user){
    std::string def;
    { std::lock_guard<std::mutex> lk(g_cfg.mtx);
    auto it=g_cfg.senhas.find(user);
    if(it==g_cfg.senhas.end()||it->second.empty()) return true;
    def=it->second; }
    std::string exp=sha256(user+": "+def);
    std::string cname=cookie_name(user);
    std::string raw=req.get_header_value("Cookie");
    size_t pos=0;
    while(pos<=raw.size()){
        while(pos<raw.size() && raw[pos]==' ') pos++;
        size_t end=raw.find(';',pos);
        if(end==std::string::npos) end=raw.size();
        std::string tok=raw.substr(pos,end-pos);
        while(!tok.empty() && tok.back()==' ') tok.pop_back();
        auto eq=tok.find('=');
        if(eq!=std::string::npos){
            std::string name=tok.substr(0,eq);
            std::string val =tok.substr(eq+1);
            if(val.size()>=2 && val.front()=='"' && val.back()=='"')
            val=val.substr(1,val.size()-2);
            if(name==cname && ct_eq(val,exp)) return true;
        }
        if(end>=raw.size()) break;
        pos=end+1;
    }
    return false;
}

static std::string page_senha(const std::string & user, const std::string & redir, bool err=false){
    std::string e=err? "<div style=\"color:red;margin-top:8px\">❌ Senha incorreta.</div>": "";
    return "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Senha</title>"
    "<style>body{font-family:monospace;background:#f4f4f4;display:flex;align-items:center;"
    "justify-content:center;min-height:100vh;margin:0}"
    ".b{background:#fff;padding:30px 40px;border:1px solid #ccc;border-radius:10px;"
    "text-align:center;min-width:300px}h2{color:#0055aa}"
    "input[type=password]{padding:8px;width:220px;border:1px solid #ccc;border-radius:4px;font-size:14px}"
    "button{margin-top:12px;padding:10px 25px;background:#0055aa;color:#fff;"
    "border:none;border-radius:4px;cursor:pointer;font-size:14px;font-weight:bold}"
    "</style></head><body><div class=\"b\"><h2>🔒 Pasta protegida</h2>"
    "<p>A pasta <b>"+html_esc(user)+"</b> requer uma senha.</p>"
    "<form method=\"POST\" action=\"/api/auth\">"
    "<input type=\"hidden\" name=\"user\" value=\""+html_esc(user)+"\">"
    "<input type=\"hidden\" name=\"redirect\" value=\""+html_esc(redir)+"\">"
    "<input type=\"password\" name=\"senha\" placeholder=\"Digite a senha...\" autofocus><br>"
    "<button type=\"submit\">Entrar</button></form>"+e+"</div></body></html>";
}

// ─── HTML / CSS / JS ─────────────────────────────────────────────────────────
static const std::string HTML_CSS = R"CSS(<style>
:root{--bg:#f4f4f4;--surface:#fff;--surface2:#f8f8f8;--border:#ccc;--border2:#eee;--text:#222;--text2:#555;--link:#0055aa;--accent:#0055aa;--accent2:#28a745;--btn-dir:#0055aa;--btn-file:#6c757d;--header-bg:#e8e8e8;--section-bg:#eee;--section-border:#0055aa;--up-border:#28a745;--up-bg:#f9fff9;--progress-bg:#ddd;--progress-fill:#28a745;--ctx-bg:#fff;--ctx-hover:#e8f0fe;--ctx-text:#222;--done-bg:#fff;--done-border:#28a745;--fsize:14px;}
[data-theme="dark"]{--bg:#1a1a2e;--surface:#16213e;--surface2:#0f3460;--border:#2a2a4a;--border2:#2a2a4a;--text:#e0e0e0;--text2:#aaa;--link:#7eb3ff;--accent:#7eb3ff;--accent2:#4fc3a1;--btn-dir:#1a6faf;--btn-file:#555;--header-bg:#0f3460;--section-bg:#0f3460;--section-border:#7eb3ff;--up-border:#4fc3a1;--up-bg:#0f1e30;--progress-bg:#0f3460;--progress-fill:#4fc3a1;--ctx-bg:#16213e;--ctx-hover:#0f3460;--ctx-text:#e0e0e0;--done-bg:#16213e;--done-border:#4fc3a1;}
[data-theme="gdrive"]{--bg:#f8f9fa;--surface:#fff;--surface2:#f1f3f4;--border:#dadce0;--border2:#e8eaed;--text:#202124;--text2:#5f6368;--link:#1a73e8;--accent:#1a73e8;--accent2:#0f9d58;--btn-dir:#1a73e8;--btn-file:#5f6368;--header-bg:#f1f3f4;--section-bg:#f1f3f4;--section-border:#1a73e8;--up-border:#0f9d58;--up-bg:#f0faf4;--progress-bg:#e8eaed;--progress-fill:#1a73e8;--ctx-bg:#fff;--ctx-hover:#e8f0fe;--ctx-text:#202124;--done-bg:#fff;--done-border:#0f9d58;}
[data-theme="onedrive"]{--bg:#f3f2f1;--surface:#fff;--surface2:#faf9f8;--border:#edebe9;--border2:#e1dfdd;--text:#201f1e;--text2:#605e5c;--link:#0078d4;--accent:#0078d4;--accent2:#107c10;--btn-dir:#0078d4;--btn-file:#605e5c;--header-bg:#faf9f8;--section-bg:#faf9f8;--section-border:#0078d4;--up-border:#107c10;--up-bg:#f0faf0;--progress-bg:#edebe9;--progress-fill:#0078d4;--ctx-bg:#fff;--ctx-hover:#eff6fc;--ctx-text:#201f1e;--done-bg:#fff;--done-border:#107c10;}
[data-theme="orange"]{--bg:#fff8f0;--surface:#fff;--surface2:#fff3e0;--border:#ffcc80;--border2:#ffe0b2;--text:#3e2000;--text2:#7c4d00;--link:#e65100;--accent:#f57c00;--accent2:#ef6c00;--btn-dir:#e65100;--btn-file:#a1887f;--header-bg:#fff3e0;--section-bg:#ffe0b2;--section-border:#f57c00;--up-border:#ef6c00;--up-bg:#fff8f0;--progress-bg:#ffe0b2;--progress-fill:#f57c00;--ctx-bg:#fff;--ctx-hover:#fff3e0;--ctx-text:#3e2000;--done-bg:#fff;--done-border:#ef6c00;}
[data-theme="purple"]{--bg:#f5f0ff;--surface:#fff;--surface2:#ede7ff;--border:#ce93d8;--border2:#e1bee7;--text:#1a0030;--text2:#6a1b9a;--link:#7b1fa2;--accent:#8e24aa;--accent2:#6a1b9a;--btn-dir:#7b1fa2;--btn-file:#9c27b0;--header-bg:#f3e5f5;--section-bg:#ede7ff;--section-border:#8e24aa;--up-border:#6a1b9a;--up-bg:#f5f0ff;--progress-bg:#e1bee7;--progress-fill:#8e24aa;--ctx-bg:#fff;--ctx-hover:#f3e5f5;--ctx-text:#1a0030;--done-bg:#fff;--done-border:#6a1b9a;}
[data-theme="slate"]{--bg:#263238;--surface:#37474f;--surface2:#2e3c43;--border:#546e7a;--border2:#455a64;--text:#eceff1;--text2:#b0bec5;--link:#80cbc4;--accent:#80cbc4;--accent2:#4db6ac;--btn-dir:#0097a7;--btn-file:#607d8b;--header-bg:#2e3c43;--section-bg:#2e3c43;--section-border:#80cbc4;--up-border:#4db6ac;--up-bg:#263238;--progress-bg:#37474f;--progress-fill:#4db6ac;--ctx-bg:#37474f;--ctx-hover:#2e3c43;--ctx-text:#eceff1;--done-bg:#37474f;--done-border:#4db6ac;}
[data-theme="neon"]{--bg:#0a0a0a;--surface:#111;--surface2:#0d1a0d;--border:#1a4a1a;--border2:#143314;--text:#00ff41;--text2:#00cc33;--link:#00ff41;--accent:#00ff41;--accent2:#00cc33;--btn-dir:#006600;--btn-file:#333;--header-bg:#0d1a0d;--section-bg:#0d1a0d;--section-border:#00ff41;--up-border:#00cc33;--up-bg:#050d05;--progress-bg:#0d1a0d;--progress-fill:#00ff41;--ctx-bg:#111;--ctx-hover:#0d1a0d;--ctx-text:#00ff41;--done-bg:#111;--done-border:#00cc33;}
[data-theme="red"]{--bg:#fff5f5;--surface:#fff;--surface2:#fff0f0;--border:#ffcdd2;--border2:#ffebee;--text:#3b0000;--text2:#b71c1c;--link:#c62828;--accent:#d32f2f;--accent2:#c62828;--btn-dir:#c62828;--btn-file:#e57373;--header-bg:#ffebee;--section-bg:#ffcdd2;--section-border:#d32f2f;--up-border:#c62828;--up-bg:#fff5f5;--progress-bg:#ffcdd2;--progress-fill:#d32f2f;--ctx-bg:#fff;--ctx-hover:#ffebee;--ctx-text:#3b0000;--done-bg:#fff;--done-border:#c62828;}
[data-theme="cyan"]{--bg:#e0f7fa;--surface:#fff;--surface2:#e0f2f1;--border:#80deea;--border2:#b2ebf2;--text:#00212a;--text2:#006064;--link:#00838f;--accent:#00838f;--accent2:#00796b;--btn-dir:#0097a7;--btn-file:#4dd0e1;--header-bg:#e0f2f1;--section-bg:#b2ebf2;--section-border:#00838f;--up-border:#00796b;--up-bg:#e0f7fa;--progress-bg:#b2ebf2;--progress-fill:#00838f;--ctx-bg:#fff;--ctx-hover:#e0f2f1;--ctx-text:#00212a;--done-bg:#fff;--done-border:#00796b;}
body{font-family:monospace;background:var(--bg);color:var(--text);padding:20px;transition:background .2s,color .2s;font-size:var(--fsize);}
.header{background:var(--surface);padding:15px;border:1px solid var(--border);border-radius:8px;margin-bottom:15px;display:flex;align-items:center;justify-content:space-between;flex-wrap:wrap;gap:8px;}
.header-title{font-weight:bold;font-size:1.1em;}
.header-controls{display:flex;gap:6px;align-items:center;}
.nav-box{background:var(--surface);padding:15px;border:1px solid var(--border);border-radius:8px;margin-bottom:20px;}
.btn{padding:8px 15px;color:#fff;text-decoration:none;margin:3px;border-radius:4px;font-weight:bold;display:inline-block;font-size:12px;}
.btn-dir{background:var(--btn-dir);}.btn-file{background:var(--btn-file);}.btn-active{background:var(--accent2) !important;}
.up-box{border:2px dashed var(--up-border);background:var(--up-bg);padding:15px;text-align:center;border-radius:8px;margin-bottom:15px;}
.progress-container{width:100%;background:var(--progress-bg);border-radius:5px;margin-top:10px;display:none;overflow:hidden;}
.progress-bar{width:0%;height:22px;background:var(--progress-fill);text-align:center;color:white;font-size:12px;line-height:22px;transition:width 0.1s;}
table{width:100%;background:var(--surface);border-collapse:collapse;border:1px solid var(--border);}
th,td{text-align:left;padding:12px;border-bottom:1px solid var(--border2);color:var(--text);}
th{background:var(--header-bg);}a{text-decoration:none;color:var(--link);}
.section-title{font-size:16px;border-left:5px solid var(--section-border);background:var(--section-bg);padding:5px 10px;margin:20px 0 10px 0;color:var(--text);}
.btn-tar{display:inline-flex;align-items:center;gap:4px;padding:3px 10px;background:var(--accent2);color:#fff;border:none;border-radius:4px;font-size:11px;cursor:pointer;text-decoration:none;font-family:monospace;white-space:nowrap;margin-left:8px;vertical-align:middle;}
.btn-tar:hover{opacity:.85;}
#ctx-menu{display:none;position:fixed;background:var(--ctx-bg);border:1px solid var(--border);border-radius:6px;box-shadow:2px 4px 14px rgba(0,0,0,.18);z-index:9999;min-width:240px;padding:4px 0;font-family:monospace;font-size:13px;}
#ctx-menu .ctx-item{padding:9px 18px;cursor:pointer;display:flex;align-items:center;gap:8px;color:var(--ctx-text);}
#ctx-menu .ctx-item:hover{background:var(--ctx-hover);}
.hdr-dropdown{position:relative;}
.hdr-pill{background:var(--surface2);border:1px solid var(--border);border-radius:20px;padding:4px 12px;cursor:pointer;font-size:12px;color:var(--text2);white-space:nowrap;user-select:none;display:flex;align-items:center;gap:5px;}
.hdr-pill:hover{background:var(--ctx-hover);color:var(--accent);}
.hdr-menu{display:none;position:absolute;top:calc(100% + 4px);right:0;background:var(--surface);border:1px solid var(--border);border-radius:10px;padding:8px;z-index:9990;box-shadow:0 4px 18px rgba(0,0,0,.18);min-width:200px;}
.hdr-menu.open{display:block;}
.hdr-menu-title{font-size:11px;font-weight:bold;color:var(--text2);padding:2px 4px 6px 4px;border-bottom:1px solid var(--border2);margin-bottom:6px;}
.theme-btn{display:flex;align-items:center;gap:8px;width:100%;border:none;background:none;cursor:pointer;padding:5px 6px;border-radius:6px;font-size:12px;color:var(--text);text-align:left;}
.theme-btn:hover{background:var(--ctx-hover);}.theme-btn.active{font-weight:bold;color:var(--accent);}
.theme-dot{width:11px;height:11px;border-radius:50%;flex-shrink:0;}
.fsize-row{display:flex;gap:4px;margin-top:4px;}
.fsize-btn{flex:1;border:1px solid var(--border);background:var(--surface);color:var(--text);cursor:pointer;padding:4px;border-radius:4px;font-size:11px;}
.fsize-btn:hover{background:var(--ctx-hover);}.fsize-btn.active{font-weight:bold;border-color:var(--accent);color:var(--accent);}
#upload-done{display:none;background:var(--done-bg);border:2px solid var(--done-border);border-radius:8px;padding:20px;margin-bottom:15px;text-align:center;}
#upload-done h3{color:var(--accent2);margin-top:0;}
.done-list{text-align:left;max-height:200px;overflow-y:auto;background:var(--surface2);border:1px solid var(--border);border-radius:4px;padding:10px;margin:10px 0;}
.done-list span{display:block;padding:2px 0;font-size:13px;color:var(--text);}
.btn-voltar{display:inline-block;background:var(--accent);color:white;padding:10px 22px;border-radius:5px;text-decoration:none;font-weight:bold;margin:5px;}
.btn-pasta{display:inline-block;background:var(--accent2);color:white;padding:10px 22px;border-radius:5px;text-decoration:none;font-weight:bold;margin:5px;}
.up-slot{border:1px solid var(--up-border);border-radius:6px;padding:10px;margin-top:10px;background:var(--surface);}
.btn-enviar{background:var(--accent2);color:#fff;border:none;padding:8px 16px;border-radius:4px;cursor:pointer;font-weight:bold;white-space:nowrap;}
.btn-enviar:hover{opacity:.85;}
.up-status{margin-top:4px;font-size:12px;font-weight:bold;color:var(--accent);min-height:18px;}
</style>)CSS";

static const std::string HTML_JS_THEME = R"JS(<script>
(function(){
var t=localStorage.getItem('houser_theme')||'default';
if(t!=='default')document.documentElement.setAttribute('data-theme',t);
var fp=localStorage.getItem('houser_fsize')||'100';
document.documentElement.style.setProperty('--fsize',Math.round(14*parseInt(fp)/100)+'px');
})();
function applyTheme(t){
if(t==='default')document.documentElement.removeAttribute('data-theme');
else document.documentElement.setAttribute('data-theme',t);
localStorage.setItem('houser_theme',t);
var TN={default:'Padr\u00e3o',dark:'Escuro',gdrive:'G. Drive',onedrive:'OneDrive',
orange:'Laranja',purple:'Roxo',slate:'Cinza',neon:'Neon',red:'Vermelho',cyan:'Ciano'};
var pill=document.getElementById('pill-tema');
if(pill)pill.childNodes[0].textContent='[ '+ (TN[t]||t)+' ]';
document.querySelectorAll('.theme-btn').forEach(function(b){b.classList.toggle('active',b.dataset.th===t);});
}
function applyFsize(p){
document.documentElement.style.setProperty('--fsize',Math.round(14*parseInt(p)/100)+'px');
localStorage.setItem('houser_fsize',p);
document.querySelectorAll('.fsize-btn').forEach(function(b){b.classList.toggle('active',b.dataset.fs===String(p));});
}
function setTheme(t){applyTheme(t);}
function setFsize(p){applyFsize(p);}
(function(){
var timers={};
var DELAY=900;
function openMenu(dd){
clearTimeout(timers[dd.id]);
dd.querySelector('.hdr-menu').classList.add('open');
}
function scheduleClose(dd){
timers[dd.id]=setTimeout(function(){
dd.querySelector('.hdr-menu').classList.remove('open');
},DELAY);
}
document.addEventListener('DOMContentLoaded',function(){
document.querySelectorAll('.hdr-dropdown').forEach(function(dd,i){
dd.id='dd'+i;
dd.addEventListener('mouseenter',function(){ openMenu(dd); });
dd.addEventListener('mouseleave',function(){ scheduleClose(dd); });
dd.querySelector('.hdr-menu').addEventListener('mouseenter',function(){ clearTimeout(timers[dd.id]); });
dd.querySelector('.hdr-menu').addEventListener('mouseleave',function(){ scheduleClose(dd); });
});
});
})();
</script>)JS";

static const std::string HTML_CTX = R"CTX(
<div id="ctx-menu">
<div class="ctx-item" id="ctx-copy-v4"> &#128203; Copiar link IPv4 </div>
<div class="ctx-item" id="ctx-copy-v6"> &#128203; Copiar link IPv6 </div>
</div>
<script>
var _ctxUrl='';
function showCtxMenu(e,href){
e.preventDefault();e.stopPropagation();_ctxUrl=href;
var m=document.getElementById('ctx-menu');m.style.display='block';
var x=e.clientX,y=e.clientY;
if(x+m.offsetWidth>window.innerWidth)x=window.innerWidth-m.offsetWidth-5;
if(y+m.offsetHeight>window.innerHeight)y=window.innerHeight-m.offsetHeight-5;
m.style.left=x+'px';m.style.top=y+'px';
}
document.addEventListener('click',function(){document.getElementById('ctx-menu').style.display='none';});
function _buildLink(tipo,relUrl){
var host=(tipo==='v4'?_SRV_V4:_SRV_V6);
if(!host) return '';
var path=relUrl;
path=path.replace(/^\/\//,'/');
if(path.charAt(0)!=='/') path='/'+path;
return window.location.protocol+'//'+host+path;
}
function _copy(t){if(navigator.clipboard){navigator.clipboard.writeText(t);}else{var x=document.createElement('textarea');x.value=t;document.body.appendChild(x);x.select();document.execCommand('copy');document.body.removeChild(x);}}
function _toast(m){var t=document.createElement('div');t.textContent=m;t.style.cssText='position:fixed;bottom:24px;left:50%;transform:translateX(-50%);background:#222;color:#fff;padding:10px 22px;border-radius:6px;font-size:14px;z-index:99999;opacity:1;transition:opacity .5s;';document.body.appendChild(t);setTimeout(function(){t.style.opacity='0';setTimeout(function(){document.body.removeChild(t);},500);},1800);}
document.getElementById('ctx-copy-v4').addEventListener('click',function(){
if(!_SRV_V4){_toast('IPv4 não disponível');return;}
var lnk=_buildLink('v4',_ctxUrl);_copy(lnk);_toast('Link IPv4 copiado!\n'+lnk);
});
document.getElementById('ctx-copy-v6').addEventListener('click',function(){
if(!_SRV_V6){_toast('IPv6 não disponível');return;}
var lnk=_buildLink('v6',_ctxUrl);_copy(lnk);_toast('Link IPv6 copiado!');
});
</script>)CTX";

static const std::string HTML_JS_UPLOAD = R"UPL(<script>
var _xhr=null;
function _uploadUrl(){
var s=window.location.search;
if(s.indexOf('user=')===-1){var m=window.location.href.match(/[?&]user=([^&]+)/);if(m)s='?user='+m[1];}
return window.location.pathname+s;
}
function startUpload(){
var fi=document.getElementById('up-files');
var fo=document.getElementById('up-folder');
if(!fi||!fo)return;
if(fi.files.length===0 && fo.files.length===0){alert('Selecione arquivos ou uma pasta.');return;}
if(_xhr && _xhr.readyState!==XMLHttpRequest.DONE){alert('Envio ja em andamento!');return;}
var fd=new FormData(),nomes=[],total=0;
for(var f of fi.files){fd.append('file',f,f.name);nomes.push(f.name);total+=f.size;}
for(var f of fo.files){var rp=f.webkitRelativePath||f.name;fd.append('file',f,rp);nomes.push(rp);total+=f.size;}
if(!nomes.length){alert('Nenhum arquivo.');return;}
var pb=document.getElementById('up-pb');
var pc=document.getElementById('up-pc');
var st=document.getElementById('up-st');
var btn=document.getElementById('up-btn');
pc.style.display='block';
pb.style.width='0%';pb.innerHTML='0%';
st.innerHTML='<span style="color:var(--accent)">'+esc(nomes[0])+'</span>'+(nomes.length>1?' e mais '+(nomes.length-1)+' arquivo(s)':'')+' — iniciando...';
btn.disabled=true;btn.style.opacity='0.5';
var t0=Date.now(),lu=0;
_xhr=new XMLHttpRequest();
_xhr.upload.onprogress=function(ev){
if(!ev.lengthComputable)return;
var now=Date.now();if(now-lu<300 && ev.loaded<ev.total)return;lu=now;
var pct=(ev.loaded/ev.total)*100;
var spd=(ev.loaded/1048576)/((now-t0)/1000||0.001);
pb.style.width=pct.toFixed(1)+'%';pb.innerHTML=pct.toFixed(1)+'%';
st.innerHTML=pct>=99?'⏳ Finalizando no servidor...':'<b>'+nomes.length+' arquivo(s)</b> — '+spd.toFixed(2)+' MB/s';
};
_xhr.onload=function(){
pc.style.display='none';
btn.disabled=false;btn.style.opacity='1';
if(_xhr.status===200){
try{
var r=JSON.parse(_xhr.responseText);
st.innerHTML='✅ '+r.files.length+' arquivo(s) enviado(s)!';
var db=document.getElementById('upload-done'),ub=document.getElementById('up-box-main');
if(db && ub){
ub.style.display='none';db.style.display='block';
var h='';
if(r.folder)h+='<span>📁 <b>Pasta: </b> '+esc(r.folder)+'</span>';
for(var fn of(r.files||[]))h+='<span>📄 '+esc(fn)+'</span>';
var dl=document.getElementById('done-list');if(dl)dl.innerHTML=h||'<span>Nenhum arquivo</span>';
var bp=document.getElementById('btn-pasta');
if(bp && r.folder){bp.href=window.location.pathname+encodeURIComponent(r.folder)+'/'+window.location.search;bp.style.display='inline-block';bp.textContent='📁 Abrir: '+r.folder;}
}else{setTimeout(function(){location.reload();},1500);}
}catch(ex){st.innerHTML='✅ Concluido!';setTimeout(function(){location.reload();},1500);}
}else{
st.innerHTML='❌ Erro '+_xhr.status+': '+_xhr.responseText.substring(0,80);
}
fi.value='';fo.value='';
};
_xhr.onerror=function(){pc.style.display='none';btn.disabled=false;btn.style.opacity='1';st.innerHTML='❌ Erro de conexao';};
_xhr.ontimeout=function(){pc.style.display='none';btn.disabled=false;btn.style.opacity='1';st.innerHTML='❌ Timeout';};
_xhr.open('POST',_uploadUrl(),true);
_xhr.send(fd);
}
function esc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;');}
</script>)UPL";

static const std::string HTML_HEADER = R"HDR(
<div class="header">
<span class="header-title"> 🏠 The Houser Server </span>
<div class="header-controls">
<div class="hdr-dropdown">
<div class="hdr-pill" id="pill-tema"> 🎨 Padrão ▼ </div>
<div class="hdr-menu">
<div class="hdr-menu-title">Tema</div>
<button class="theme-btn" data-th="default" onclick="setTheme('default')"> <span class="theme-dot" style="background:#0055aa"></span>Padrão</button>
<button class="theme-btn" data-th="dark"     onclick="setTheme('dark')"> <span class="theme-dot" style="background:#1a1a2e;border:1px solid #7eb3ff"></span>Escuro</button>
<button class="theme-btn" data-th="gdrive"   onclick="setTheme('gdrive')"> <span class="theme-dot" style="background:#1a73e8"></span>G. Drive</button>
<button class="theme-btn" data-th="onedrive" onclick="setTheme('onedrive')"> <span class="theme-dot" style="background:#0078d4"></span>OneDrive</button>
<button class="theme-btn" data-th="orange"   onclick="setTheme('orange')"> <span class="theme-dot" style="background:#f57c00"></span>Laranja</button>
<button class="theme-btn" data-th="purple"   onclick="setTheme('purple')"> <span class="theme-dot" style="background:#8e24aa"></span>Roxo</button>
<button class="theme-btn" data-th="slate"    onclick="setTheme('slate')"> <span class="theme-dot" style="background:#546e7a;border:1px solid #80cbc4"></span>Cinza</button>
<button class="theme-btn" data-th="neon"     onclick="setTheme('neon')"> <span class="theme-dot" style="background:#0a0a0a;border:1px solid #00ff41"></span>Neon</button>
<button class="theme-btn" data-th="red"      onclick="setTheme('red')"> <span class="theme-dot" style="background:#d32f2f"></span>Vermelho</button>
<button class="theme-btn" data-th="cyan"     onclick="setTheme('cyan')"> <span class="theme-dot" style="background:#00838f"></span>Ciano</button>
</div>
</div>
<div class="hdr-dropdown">
<div class="hdr-pill" id="pill-fonte"> 🔤 Normal ▼ </div>
<div class="hdr-menu">
<div class="hdr-menu-title">Tamanho do texto</div>
<div class="fsize-row">
<button class="fsize-btn" data-fs="100" onclick="setFsize('100')">Normal</button>
<button class="fsize-btn" data-fs="120" onclick="setFsize('120')">+20%</button>
<button class="fsize-btn" data-fs="140" onclick="setFsize('140')">+40%</button>
<button class="fsize-btn" data-fs="150" onclick="setFsize('150')">+50%</button>
</div>
</div>
</div>
</div>
</div>
<script>
(function(){var t=localStorage.getItem('houser_theme')||'default';var fp=localStorage.getItem('houser_fsize')||'100';applyTheme(t);applyFsize(fp);})();
</script>)HDR";

// ─── Gera listagem HTML ───────────────────────────────────────────────────────
static std::string build_listing(
const std::string& fspath, const std::string& url_path,
const std::string& usuario, bool pode_upload,
const std::string& v4p, const std::string& v6p)
{
    std::vector<std::string> dirs, files;
    try {
        for(auto& e : fs::directory_iterator(u2w(fspath))){
            std::string n = u8str(e.path().filename().u8string());
            if(e.is_directory()) dirs.push_back(n);
            else files.push_back(n);
        }
    } catch(...) {}

    auto ci=[](const std::string& a,const std::string& b){
        std::string la=a,lb=b;
        std::transform(la.begin(),la.end(),la.begin(),::tolower);
        std::transform(lb.begin(),lb.end(),lb.begin(),::tolower);
        return la<lb;
    };
    std::sort(dirs.begin(),dirs.end(),ci);
    std::sort(files.begin(),files.end(),ci);

    std::ostringstream o;
    o << "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
    << "<link rel=\"stylesheet\" href=\"https://cdnjs.cloudflare.com/ajax/libs/font-awesome/6.4.0/css/all.min.css\">"
    << HTML_CSS << HTML_JS_THEME << HTML_CTX << HTML_JS_UPLOAD << HTML_HEADER;

    o << "<div class=\"nav-box\"><b> 📁 PASTAS: </b><br>";
    { std::lock_guard<std::mutex> lk(g_cfg.mtx);
    for(auto &[u,p]:g_cfg.pastas){
        if(fs::is_directory(u2w(p))){
            std::string act=(u==usuario)? " btn-active ":" ";
            o << "<a href=\"/?user=" << url_encode(u) << "\" class=\"btn btn-dir " << act << "\">" << html_esc(u) << "</a>";
        }
    }
    o << "<br><br><b> 📄 ARQUIVOS: </b><br>";
    for(auto &[u,p]:g_cfg.pastas){
        if(fs::is_regular_file(u2w(p)))
        o << "<a href=\"/?user=" << url_encode(u) << "\" class=\"btn btn-file\">" << html_esc(u) << "</a>";
    }
    }
    o << "</div>";

    // Decodifica a URL uma única vez para obter o path real
    std::string decoded_path = url_decode_path(url_path);
    auto qpos = decoded_path.find('?');
    if(qpos != std::string::npos) decoded_path = decoded_path.substr(0, qpos);
    std::string encoded_base = encode_path_segments(decoded_path);

    // Lambda para construir URLs de forma segura, evitando barras duplas ou URLs relativas sem path
    auto build_path = [&](const std::string& extra) -> std::string {
        if(encoded_base.empty()) return "/" + extra;
        return encoded_base + "/" + extra;
    };

    std::string current_url = build_path("?user=" + url_encode(usuario));
    o << "<div id=\"upload-done\"><h3> ✅ Envio Concluído! </h3>"
    << "<div class=\"done-list\" id=\"done-list\"></div>"
    << "<a href=\"" << html_esc(current_url) << "\" class=\"btn-voltar\"> &#8592; Voltar </a>"
    << "<a href=\"#\" id=\"btn-pasta\" class=\"btn-pasta\" style=\"display:none;\"> </a></div>";

    if(pode_upload){
        o << "<div class=\"up-box\" id=\"up-box-main\">"
        << "<div style=\"font-weight:bold;margin-bottom:10px;\"> 📥 Enviar para: " << html_esc(usuario) << "</div>"
        << "<div style=\"display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin-bottom:8px;\">"
        << "<label style=\"cursor:pointer;background:var(--btn-dir);color:#fff;padding:7px 14px;border-radius:4px;font-size:13px;font-weight:bold;white-space:nowrap;\">"
        << " 📄 Arquivos <input type=\"file\" id=\"up-files\" multiple style=\"display:none;\"> </label>"
        << "<label style=\"cursor:pointer;background:var(--btn-file);color:#fff;padding:7px 14px;border-radius:4px;font-size:13px;font-weight:bold;white-space:nowrap;\">"
        << " 📁 Pasta <input type=\"file\" id=\"up-folder\" multiple webkitdirectory style=\"display:none;\"> </label>"
        << "<button id=\"up-btn\" onclick=\"startUpload()\" class=\"btn-enviar\"> ▶ Enviar </button>"
        << "</div>"
        << "<div id=\"up-names\" style=\"font-size:12px;color:var(--text2);min-height:18px;\"></div>"
        << "<div class=\"progress-container\" id=\"up-pc\"><div class=\"progress-bar\" id=\"up-pb\">0%</div></div>"
        << "<div class=\"up-status\" id=\"up-st\"></div>"
        << "</div>";
    }

    o << "<h2>Navegando em: " << html_esc(usuario) << "</h2>";

    // BOTÃO VOLTAR CORRIGIDO
    std::string up_decoded = decoded_path;
    if(!up_decoded.empty() && up_decoded.back()=='/') up_decoded.pop_back();
    if(!up_decoded.empty() && up_decoded!="/"){
        auto sl = up_decoded.rfind('/');
        std::string parent_path = (sl != std::string::npos) ? up_decoded.substr(0, sl + 1) : "/";
        if(parent_path.empty()) parent_path = "/";
        
        std::string parent_encoded = encode_path_segments(parent_path);
        std::string parent_url;
        if(parent_encoded.empty()) {
            parent_url = "/?user=" + url_encode(usuario);
        } else {
            parent_url = parent_encoded + "?user=" + url_encode(usuario);
        }
        
        o << "<a href=\"" << html_esc(parent_url) << "\">"
        << "<b><i class=\"fa-solid fa-arrow-left\"></i> [ Voltar ]</b></a><br>";
    }

    std::string cur_sub = decoded_path;
    if(!cur_sub.empty() && cur_sub[0]=='/') cur_sub = cur_sub.substr(1);
    while(!cur_sub.empty() && cur_sub.back()=='/') cur_sub.pop_back();

    o << "<div style=\"margin:8px 0 4px 0;\"><a class=\"btn-tar\" href=\"/api/tar?user="
    << url_encode(usuario) << "&path=" << url_encode(cur_sub)
    << "\" title=\"Baixar como .tar\"> ⬇ Baixar pasta como .tar </a></div>";

    if(!dirs.empty()){
        o << "<div class=\"section-title\"><b>Pastas</b></div><table>";
        for(auto & n:dirs){
            std::string dir_url = build_path(url_encode(n) + "/?user=" + url_encode(usuario));
            std::string sub_tar = cur_sub.empty() ? n : (cur_sub + "/" + n);
            std::string tar_url = "/api/tar?user=" + url_encode(usuario) + "&path=" + url_encode(sub_tar);
            std::string dir_url_js=dir_url;
            {size_t p=0;while((p=dir_url_js.find("'",p))!=std::string::npos){dir_url_js.replace(p,1,"\\'");p+=2;}}
            o << "<tr oncontextmenu=\"showCtxMenu(event,'" << dir_url_js << "');return false;\" style=\"cursor:context-menu;\">"
            << "<td><i class=\"fa-solid fa-folder\"></i> <a href=\"" << html_esc(dir_url) << "\">" << html_esc(n) << "/"
            << "</a><a class=\"btn-tar\" href=\"" << html_esc(tar_url) << "\"> ⬇ .tar </a></td>"
            << "<td style=\"text-align:right\">-</td></tr>";
        }
        o << "</table>";
    }
    
    if(!files.empty()){
        o << "<div class=\"section-title\"><b>Arquivos</b></div><table>";
        for(auto & n:files){
            uintmax_t sz=0;
            try{ sz=fs::file_size(fs::path(u2w(fspath)) / fs::path(u2w(n))); }catch(...){}
            std::string file_url = build_path(url_encode(n) + "?user=" + url_encode(usuario));
            std::string file_url_js=file_url;
            {size_t p=0;while((p=file_url_js.find("'",p))!=std::string::npos){file_url_js.replace(p,1,"\\'");p+=2;}}
            o << "<tr oncontextmenu=\"showCtxMenu(event,'" << file_url_js << "');return false;\" style=\"cursor:context-menu;\">"
            << "<td><i class=\"fa-solid fa-file\"></i> <a href=\"" << html_esc(file_url) << "\">" << html_esc(n) << "</a></td>"
            << "<td style=\"text-align:right\"><b>" << fmt_sz(sz) << "</b></td></tr>";
        }
        o << "</table>";
    }

    o << "<script>var _SRV_V4=\"" << v4p << "\";var _SRV_V6=\"" << v6p << "\";</script>"
    << "</body></html>";
    return o.str();
}

static std::string translate(const std::string& base, const std::string& url_path){
    std::string p = url_decode_path(url_path);
    auto q=p.find('?'); if(q!=std::string::npos) p=p.substr(0,q);
    if(!p.empty()&&p[0]=='/') p=p.substr(1);
    while(!p.empty()&&p.back()=='/') p.pop_back();
    if(p.empty()) return base;
    return safe_join(base,p);
}

// ─── Serve arquivo ────────────────────────────────────────────────────────────
static constexpr size_t SEND_BUF = 256*1024;
static void serve_file(const httplib::Request& req, httplib::Response& res,
const std::string& fspath, const std::string& nm)
{
    uintmax_t sz=0;
    std::filesystem::file_time_type mtime;
    try{ 
        fs::path fp(u2w(fspath));
        sz=fs::file_size(fp); 
        mtime=fs::last_write_time(fp); 
    }
    catch(...){ res.status=404; return; }
    conn_reg(req.remote_addr, "⬇ Baixando ",nm,(int64_t)sz);

    std::string disp="attachment; filename=\""+nm+"\"; filename*=UTF-8''"+url_encode(nm);
    res.set_header("Content-Disposition",disp);
    res.set_header("Accept-Ranges","bytes");
    res.set_header("Connection","keep-alive");
    res.set_header("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0");
    res.set_header("Pragma", "no-cache");
    res.set_header("Expires", "0");

    auto mt_sec=std::chrono::duration_cast<std::chrono::seconds>(mtime.time_since_epoch()).count();
    char etag[64]; snprintf(etag,sizeof(etag), "\"%llx-%llx\"",(unsigned long long)sz,(unsigned long long)mt_sec);
    res.set_header("ETag",etag);
    std::time_t mt_t=(std::time_t)mt_sec;
    char lm[64]={};
    if(struct tm* gmt=gmtime(&mt_t)) strftime(lm,sizeof(lm), "%a, %d %b %Y %H:%M:%S GMT",gmt);
    if(lm[0]) res.set_header("Last-Modified",lm);

    int64_t rs=0, re=(int64_t)sz-1; bool has_range=false;
    std::string rng=req.get_header_value("Range");
    if(!rng.empty() && rng.rfind("bytes=",0)==0){
        try{
            std::string rv=rng.substr(6);
            rv.erase(std::remove(rv.begin(),rv.end(),' '),rv.end());
            auto dash=rv.find('-');
            if(dash!=std::string::npos){
                std::string s1=rv.substr(0,dash),s2=rv.substr(dash+1);
                auto digits=[](const std::string & s){return !s.empty() && s.size()<20 && std::all_of(s.begin(),s.end(),::isdigit);};
                if(s1.empty() && digits(s2)){ int64_t t=std::stoll(s2); rs=std::max((int64_t)0,(int64_t)sz-t); re=(int64_t)sz-1; }
                else{ if(digits(s1)) rs=std::stoll(s1); if(digits(s2)) re=std::stoll(s2); }
                rs=std::max((int64_t)0,rs); re=std::min((int64_t)sz-1,re);
                if(rs<=re && rs<(int64_t)sz) has_range=true;
                else{ res.status=416; res.set_header("Content-Range","bytes */"+std::to_string(sz)); conn_rem(); return; }
            }
        }catch(...){}
    }

    int64_t send_len=re-rs+1;
    if(has_range){
        res.status=206;
        res.set_header("Content-Range","bytes "+std::to_string(rs)+"-"+std::to_string(re)+"/"+std::to_string(sz));
    }
    res.set_header("Content-Length",std::to_string(send_len));

    auto f=std::make_shared<std::ifstream>(u2w(fspath).c_str(),std::ios::binary);
    if(!f->is_open()){ res.status=500; conn_rem(); return; }
    f->seekg(rs);

    res.set_content_provider(
    (size_t)send_len, "application/octet-stream",
    [f,rs](size_t /*offset*/, size_t length, httplib::DataSink & sink)->bool{
        std::vector<char> buf(std::min(length,(size_t)SEND_BUF));
        size_t left=length;
        while(left>0){
            size_t tr=std::min(buf.size(),left);
            f->read(buf.data(),(std::streamsize)tr);
            size_t got=(size_t)f->gcount();
            if(!got) break;
            if(!sink.write(buf.data(),got)) return false;
            left-=got;
            conn_bytes(rs+(int64_t)(length-left));
        } 
        return true;
    },
    [f](bool){ f->close(); conn_rem(); }
    );
}

// ─── Rotas HTTP ──────────────────────────────────────────────────────────────
static void setup_routes(httplib::Server& srv){
    srv.Post("/api/auth",[](const httplib::Request & req, httplib::Response & res,
    const httplib::ContentReader & cr)
    {
        std::string body;
        cr([&](const char* data, size_t len){ body.append(data,len); return true; });

        if(bf_blk(req.remote_addr)){
            res.status=429; res.set_content("429 Muitas tentativas.","text/plain"); return;
        }
        auto p=parse_qs(body);
        std::string user  = p.count("user")    ? p["user"]    : "";
        std::string senha = p.count("senha")   ? p["senha"]   : "";
        std::string redir = p.count("redirect")? p["redirect"]: "/";
        if(redir.empty()||redir[0]!='/') redir="/?user="+url_encode(user);

        std::string correta;
        { std::lock_guard<std::mutex> lk(g_cfg.mtx);
        auto it=g_cfg.senhas.find(user);
        if(it!=g_cfg.senhas.end()) correta=it->second; }

        if(!correta.empty() && senha==correta){
            std::string h=sha256(user+": "+correta);
            std::string cn=cookie_name(user);
            res.status=302;
            res.set_header("Location", redir);
            res.set_header("Set-Cookie", cn+"="+h+"; Path=/; HttpOnly; SameSite=Lax");
            res.set_header("Content-Length","0");
        } else {
            bf_reg(req.remote_addr);
            res.status=302;
            res.set_header("Location", "/api/senha?user="+url_encode(user)+
            "&redirect="+url_encode(redir)+"&erro=1");
            res.set_header("Content-Length","0");
        }
    });

    srv.Get("/api/senha",[](const httplib::Request & req,httplib::Response & res){
        std::string user=req.has_param("user")?req.get_param_value("user"):"";
        std::string redir=req.has_param("redirect")?req.get_param_value("redirect"):"/";
        bool err=req.has_param("erro") && req.get_param_value("erro")=="1";
        res.set_content(page_senha(user,redir,err),"text/html; charset=utf-8");
    });

    srv.Get("/api/status",[](const httplib::Request &,httplib::Response & res){
        auto snaps=conn_snap(); json j=json::array();
        for(auto & c:snaps)
        j.push_back({{"ip",c.ip},{"acao",c.acao},{"arquivo",c.arquivo},
        {"bytes_feitos",c.bytes_feitos},{"bytes_total",c.bytes_total},
        {"speed_instant",c.speed_instant}});
        res.set_header("Cache-Control","no-store");
        res.set_content(j.dump(),"application/json");
    });

    srv.Get("/api/tar",[](const httplib::Request & req,httplib::Response & res){
        std::string user=req.has_param("user")?req.get_param_value("user"):"";
        std::string subpath = req.has_param("path") ? req.get_param_value("path") : ""; 
        
        std::string base_path;
        { std::lock_guard<std::mutex> lk(g_cfg.mtx);
        auto it=g_cfg.pastas.find(user);
        if(it==g_cfg.pastas.end()){ res.status=404; return; }
        base_path=it->second; }
        if(!check_senha(req,user)){
            res.status=403; res.set_content("Senha necessária","text/plain"); return;
        }
        while(!subpath.empty() && (subpath[0]=='/'||subpath[0]=='\\')) subpath.erase(0,1);
        std::string full=subpath.empty()?base_path:safe_join(base_path,subpath);
        if(!is_child_of(base_path,full) && full!=base_path){ res.status=403; return; }

        if(!fs::is_directory(u2w(full))){ res.status=404; return; }
        std::string nm = u8str(fs::path(u2w(full)).filename().u8string());
        if(nm.empty()) nm="pasta"; nm+=".tar";
        conn_reg(req.remote_addr, "⬇ TAR ",nm,0);

        struct Entry{ std::string rel; std::wstring wpath; bool isdir; uintmax_t sz; };
        auto entries=std::make_shared<std::vector<Entry>>();
        uintmax_t total_size=0;
        try{
            for(auto & e:fs::recursive_directory_iterator(
                u2w(full),fs::directory_options::skip_permission_denied)){
                std::string rel = u8str(fs::relative(e.path(), u2w(full)).u8string());
                std::replace(rel.begin(),rel.end(),'\\','/');
                uintmax_t sz=0;
                if(!e.is_directory()) try{sz=fs::file_size(e.path());}catch(...){}
                entries->push_back({rel, e.path().wstring(), e.is_directory(), sz});
                total_size += 512;
                if(!e.is_directory() && sz>0)
                total_size += sz + (512-(sz%512))%512;
            }
        }catch(...){}
        total_size += 1024; 

        auto mkhdr=[](const std::string & name,uintmax_t size,bool isdir)->std::array<char,512>{
            std::array<char,512> h{};
            h.fill(0); 
            std::string n2=name.substr(0,99);
            std::memcpy(h.data(), n2.c_str(), n2.size());
            if (isdir) std::memcpy(h.data() + 100, "0000755", 7);
            else std::memcpy(h.data() + 100, "0000644", 7);
            std::memcpy(h.data() + 108, "0000000", 7);
            std::memcpy(h.data() + 116, "0000000", 7);
            char szb[12]; snprintf(szb, sizeof(szb), "%011llo ", (unsigned long long)size);
            std::memcpy(h.data() + 124, szb, 12);
            std::memcpy(h.data() + 136, "00000000000", 11);
            std::memcpy(h.data() + 147, " ", 1);
            std::memset(h.data() + 148, ' ', 8);
            h[156] = isdir ? '5' : '0';
            std::memcpy(h.data() + 257, "ustar", 5);
            h[262] = ' '; h[263] = ' ';
            std::memcpy(h.data() + 264, "00", 2);
            unsigned int cs = 0;
            for (int i = 0; i < 512; i++) cs += (unsigned char)h[i];
            char csb[8]; snprintf(csb, sizeof(csb), "%06o", cs);
            csb[6] = '\0'; csb[7] = ' ';
            std::memcpy(h.data() + 148, csb, 8);
            return h;
        };

        res.set_header("Content-Disposition","attachment; filename=\""+nm+"\"");
        res.set_header("Connection","close");
        res.set_header("Content-Length",std::to_string(total_size));

        struct St {
            std::vector<Entry> entries;
            std::function<std::array<char,512>(const std::string&,uintmax_t,bool)> mkhdr;
        };
        auto st=std::make_shared<St>();
        st->entries=std::move(*entries);
        st->mkhdr=mkhdr;

        struct Pos {
            size_t entry_idx=0;
            int    phase=0;
            uintmax_t frem=0, pad=0;
            std::ifstream f;
            uintmax_t file_offset=0;
            bool released=false;
        };
        auto pos=std::make_shared<Pos>();

        res.set_content_provider(
        total_size, "application/x-tar",
        [st,pos](size_t offset, size_t length, httplib::DataSink & sink)->bool{
            (void)offset;
            const char ZERO[512]={};
            size_t sent=0;
            while(sent<length){
                if(pos->entry_idx>=st->entries.size()){
                    size_t need=std::min(length-sent,(size_t)1024);
                    if(!sink.write(ZERO,need)) return false;
                    sent+=need; break;
                }
                auto & e=st->entries[pos->entry_idx];
                if(pos->phase==0){
                    std::string rel=e.isdir?(e.rel+"/"):e.rel;
                    auto h=st->mkhdr(rel,e.isdir?0:e.sz,e.isdir);
                    size_t need=std::min(length-sent,(size_t)512);
                    if(!sink.write(h.data(),need)) return false;
                    sent+=need;
                    if(e.isdir||e.sz==0){ pos->entry_idx++; pos->phase=0; }
                    else{
                        pos->phase=1; pos->frem=e.sz;
                        pos->pad=(512-(e.sz%512))%512;
                        pos->file_offset=0;
                        pos->f.open(e.wpath.c_str(), std::ios::binary);
                    }
                } else if(pos->phase==1){
                    char fb[32768];
                    size_t tr=std::min({(uintmax_t)sizeof(fb),pos->frem,(uintmax_t)(length-sent)});
                    pos->f.read(fb,(std::streamsize)tr);
                    size_t got=(size_t)pos->f.gcount();
                    if(!got){ pos->frem=0; pos->phase=2; continue; }
                    if(!sink.write(fb,got)) return false;
                    sent+=got; pos->frem-=got; pos->file_offset+=got;
                    conn_bytes((int64_t)pos->file_offset);
                    if(!pos->frem) pos->phase=2;
                } else {
                    if(pos->pad>0){
                        size_t need=std::min((uintmax_t)(length-sent),pos->pad);
                        if(!sink.write(ZERO,need)) return false;
                        sent+=need; pos->pad-=need;
                    }
                    if(!pos->pad){
                        pos->f.close(); pos->entry_idx++; pos->phase=0;
                    }
                }
            }
            return true;
        },
        [](bool){ conn_rem(); }
        );
    });

    srv.Post("/(.*)",[](const httplib::Request & req, httplib::Response & res,
    const httplib::ContentReader & cr)
    {
        std::string user;
        if(req.has_param("user")) user=req.get_param_value("user");
        if(user.empty()){
            cr([](const char*,size_t){return true;});
            res.status=403; res.set_content("Acesso negado","text/plain"); return;
        }
        std::string base_path; bool upl_ok=false;
        { std::lock_guard<std::mutex> lk(g_cfg.mtx);
        auto it=g_cfg.pastas.find(user);
        if(it!=g_cfg.pastas.end()) base_path=it->second;
        auto ui=g_cfg.uploads.find(user);
        if(ui!=g_cfg.uploads.end()) upl_ok=ui->second; }
        if(base_path.empty()||!upl_ok){
            cr([](const char*,size_t){return true;});
            res.status=403; res.set_content("Upload desabilitado","text/plain"); return;
        }
        if(!check_senha(req,user)){
            cr([](const char*,size_t){return true;});
            res.status=403; res.set_content("Senha necessária","text/plain"); return;
        }
        std::string dest=translate(base_path,req.path);
        if(!is_child_of(base_path,dest) && dest!=base_path){
            cr([](const char*,size_t){return true;});
            res.status=403; return;
        }
        conn_reg(req.remote_addr, "⬆ Enviando ","aguardando...",0);

        std::vector<std::string> files;
        std::string folder;
        std::shared_ptr<std::ofstream> cur_ofs;
        int64_t total_bytes=0;

        if(req.is_multipart_form_data()){
            cr(
            [&](const httplib::MultipartFormData & mfd)->bool{
                if(cur_ofs && cur_ofs->is_open()) cur_ofs->close();
                cur_ofs.reset();
                if(mfd.filename.empty()) return true;
                std::string name=url_decode(mfd.filename);
                std::replace(name.begin(),name.end(),'\\','/');
                while(name.find("../")!=std::string::npos) name.erase(name.find("../"),3);
                while(!name.empty() && name[0]=='/') name.erase(0,1);
                if(name.empty()||is_win_reserved(name)) return true;
                std::string fpath=safe_join(dest,name);
                if(!is_child_of(dest,fpath) && fpath!=dest) return true;

                std::wstring wparent = fs::path(u2w(fpath)).parent_path().wstring();
                std::string parent = w2u(wparent);
                if(!is_child_of(dest,parent) && parent!=dest) return true;
                try{ fs::create_directories(u2w(parent)); }catch(...){ return true; }
                
                cur_ofs=std::make_shared<std::ofstream>(u2w(fpath).c_str(),std::ios::binary|std::ios::trunc);
                conn_arq(name);
                files.push_back(name);
                auto sl=name.find('/');
                if(sl!=std::string::npos && folder.empty()) folder=name.substr(0,sl);
                return true;
            },
            [&](const char* data,size_t len)->bool{
                if(cur_ofs && cur_ofs->is_open()){
                    cur_ofs->write(data,(std::streamsize)len);
                    total_bytes+=(int64_t)len;
                    conn_bytes(total_bytes);
                }
                return true;
            }
            );
        } else {
            cr([](const char*,size_t){return true;});
        }
        if(cur_ofs && cur_ofs->is_open()) cur_ofs->close();
        conn_rem();
        json j; j["status"]="ok"; j["files"]=files; j["folder"]=folder;
        res.set_content(j.dump(),"application/json");
    });

    srv.Get("/(.*)",[](const httplib::Request & req,httplib::Response & res){
        std::string user;
        if(req.has_param("user")) user=req.get_param_value("user");

        if(user.empty() && req.path=="/"){
            std::string pad;
            { std::lock_guard<std::mutex> lk(g_cfg.mtx); pad=g_cfg.padrao; }
            if(!pad.empty()){
                std::lock_guard<std::mutex> lk(g_cfg.mtx);
                if(g_cfg.pastas.count(pad)){
                    res.status=302;
                    res.set_header("Location","/?user="+url_encode(pad));
                    res.set_header("Content-Length","0"); return;
                }
            }
            std::ostringstream o;
            o << "<!DOCTYPE html><html><head><meta charset=\"utf-8\">" << HTML_CSS << HTML_JS_THEME << HTML_HEADER;
            o << "<div class=\"nav-box\"><b> 📁 Pastas compartilhadas: </b><br>";
            { std::lock_guard<std::mutex> lk(g_cfg.mtx);
            for(auto &[u,p]:g_cfg.pastas){
                std::string cls=fs::is_directory(u2w(p))?"btn-dir":"btn-file";
                o << "<a href=\"/?user=" << url_encode(u) << "\" class=\"btn " << cls << "\">" << html_esc(u) << "</a>";
            }
            }
            std::string v4p=g_v4.empty()?"":g_v4+": "+g_porta;
            std::string v6p=g_v6.empty()?"":"["+g_v6+"]: "+g_porta;
            o << "</div><script>var _SRV_V4=\"" << v4p << "\";var _SRV_V6=\"" << v6p << "\";</script></body></html>";
            res.set_content(o.str(),"text/html; charset=utf-8"); return;
        }

        std::string base_path;
        if(!user.empty()){
            std::lock_guard<std::mutex> lk(g_cfg.mtx);
            auto it=g_cfg.pastas.find(user);
            if(it==g_cfg.pastas.end()){ res.status=404; return; }
            base_path=it->second;
        }
        if(base_path.empty()){ res.status=404; return; }

        if(!check_senha(req,user)){
            std::string cur_url=req.path;
            if(!user.empty()) cur_url+="?user="+url_encode(user);
            res.set_content(page_senha(user,cur_url),"text/html; charset=utf-8");
            return;
        }

        if(fs::is_regular_file(u2w(base_path))){
            serve_file(req,res,base_path, u8str(fs::path(u2w(base_path)).filename().u8string()));
            return;
        }

        std::string fspath=translate(base_path,req.path);

        if(!is_child_of(base_path,fspath) && fspath!=base_path){
            res.status=403; return;
        }

        if(fs::is_regular_file(u2w(fspath))){
            serve_file(req,res,fspath, u8str(fs::path(u2w(fspath)).filename().u8string()));
            return;
        }
        if(fs::is_directory(u2w(fspath))){
            bool pod_up=false;
            { std::lock_guard<std::mutex> lk(g_cfg.mtx);
            auto it=g_cfg.uploads.find(user);
            if(it!=g_cfg.uploads.end()) pod_up=it->second; }
            std::string v4p=g_v4.empty()?"":g_v4+": "+g_porta;
            std::string v6p=g_v6.empty()?"":"["+g_v6+"]: "+g_porta;
            res.set_content(
            build_listing(fspath,req.path,user,pod_up,v4p,v6p),
            "text/html; charset=utf-8");
            return;
        }
        res.status=404; res.set_content("Not found","text/plain");
    });
}

// ─── Servidor ────────────────────────────────────────────────────────────────
static std::unique_ptr<httplib::Server> g_srv, g_srv6;
static std::thread g_t, g_t6;
static std::atomic<bool> g_running{false};
static void config_srv(httplib::Server & s){
    s.set_keep_alive_max_count(200);
    s.set_keep_alive_timeout(30);
    s.set_read_timeout(300,0);
    s.set_write_timeout(300,0);
    s.new_task_queue=[]{ return new httplib::ThreadPool(64); };
    s.set_payload_max_length(std::numeric_limits<size_t>::max());
    setup_routes(s);
}
static void start_srv4(int p){ g_srv=std::make_unique<httplib::Server>(); config_srv(*g_srv); g_running=true; g_srv->listen("0.0.0.0",p); g_running=false; }
static void start_srv6(int p){ g_srv6=std::make_unique<httplib::Server>(); config_srv(*g_srv6); g_srv6->listen("::",p); }
static void stop_all(){ if(g_srv)g_srv->stop(); if(g_srv6)g_srv6->stop(); if(g_t.joinable())g_t.join(); if(g_t6.joinable())g_t6.join(); }

// ─── GUI Win32 ───────────────────────────────────────────────────────────────
enum{
    IDC_PORTA=101,IDC_BTN_PORTA,IDC_BTN_V4,IDC_BTN_V6,
    IDC_LIST_PASTAS,IDC_CONN_LIST,
    IDC_BTN_PASTA,IDC_BTN_UPLOAD,IDC_BTN_ARQUIVO,
    IDC_BTN_RENAME,IDC_BTN_REMOVE,IDC_BTN_SENHA,IDC_BTN_NOSSENHA,
    IDC_TIMER_CONN=200,IDC_TIMER_IP=201,
    IDM_CTX_CPV4=1001,IDM_CTX_CPV6,IDM_CTX_PADRAO,IDM_CTX_RMPADRAO,
    WM_TRAY=WM_USER+1,IDI_TRAY=1,IDM_TRAY_ABRIR=2001,IDM_TRAY_SAIR
};
static HWND g_hwnd=nullptr,g_list=nullptr,g_conn=nullptr,g_eporta=nullptr;
static HWND g_bv4=nullptr,g_bv6=nullptr;
static NOTIFYICONDATAW g_nid={}; static bool g_tray=false;

static void clip(const std::string& t){
    if(!OpenClipboard(g_hwnd)) return; EmptyClipboard();
    auto w=u2w(t); HGLOBAL hg=GlobalAlloc(GMEM_MOVEABLE,(w.size()+1)*sizeof(wchar_t));
    if(hg){ auto p=(wchar_t*)GlobalLock(hg); if(p){ std::memcpy(p,w.data(),(w.size()+1)*sizeof(wchar_t)); GlobalUnlock(hg); } SetClipboardData(CF_UNICODETEXT,hg); }
    CloseClipboard();
}

static std::string input_dlg(HWND par, const std::string & prompt, const std::string & def=""){
    struct DD{ HWND edit; std::string result; bool ok,done; } dd={nullptr,def,false,false};
    static DD* pdd=nullptr; pdd=&dd;
    HWND dlg=CreateWindowExW(WS_EX_DLGMODALFRAME|WS_EX_TOPMOST,L"STATIC",
    u2w(prompt.substr(0,80)).c_str(),WS_POPUP|WS_CAPTION|WS_SYSMENU,
    0,0,370,140,par,nullptr,GetModuleHandle(nullptr),nullptr);
    if(!dlg) return def;
    int sw=GetSystemMetrics(SM_CXSCREEN),sh=GetSystemMetrics(SM_CYSCREEN);
    SetWindowPos(dlg,HWND_TOP,(sw-370)/2,(sh-140)/2,370,140,SWP_NOZORDER);
    dd.edit=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",u2w(def).c_str(),
    WS_CHILD|WS_VISIBLE|ES_AUTOHSCROLL,10,32,340,24,dlg,(HMENU)100,GetModuleHandle(nullptr),nullptr);
    CreateWindowExW(0,L"BUTTON",L"OK",WS_CHILD|WS_VISIBLE|BS_DEFPUSHBUTTON|WS_TABSTOP,
    100,70,80,26,dlg,(HMENU)IDOK,GetModuleHandle(nullptr),nullptr);
    CreateWindowExW(0,L"BUTTON",L"Cancelar",WS_CHILD|WS_VISIBLE|WS_TABSTOP,
    195,70,100,26,dlg,(HMENU)IDCANCEL,GetModuleHandle(nullptr),nullptr);
    static WNDPROC op=nullptr;
    op=(WNDPROC)SetWindowLongPtrW(dlg,GWLP_WNDPROC,(LONG_PTR)+[](HWND h,UINT m,WPARAM w,LPARAM l)->LRESULT{
        if(m==WM_COMMAND){
            if(LOWORD(w)==IDOK){ wchar_t buf[1024]={}; GetWindowTextW(GetDlgItem(h,100),buf,1023);
            pdd->result=::w2u(buf); pdd->ok=true; pdd->done=true; DestroyWindow(h); return 0; }
            if(LOWORD(w)==IDCANCEL){ pdd->ok=false; pdd->done=true; DestroyWindow(h); return 0; }
        }
        if(m==WM_DESTROY){ pdd->done=true; return 0; }
        return CallWindowProcW(op,h,m,w,l);
    });
    SendMessageW(dd.edit,EM_SETSEL,0,-1); SetFocus(dd.edit);
    ShowWindow(dlg,SW_SHOW); EnableWindow(par,FALSE);
    MSG msg; while(!dd.done && GetMessageW(&msg,nullptr,0,0)){
        if(!IsDialogMessageW(dlg,&msg)){ TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(par,TRUE); if(IsWindow(dlg)) DestroyWindow(dlg);
    SetForegroundWindow(par); return dd.ok?dd.result:"";
}

static std::vector<std::string> g_lista_nomes;
static std::string get_sel(){
    int idx=(int)SendMessageW(g_list,LB_GETCURSEL,0,0);
    if(idx==LB_ERR) return {};
    INT_PTR ni=(INT_PTR)SendMessageW(g_list,LB_GETITEMDATA,idx,0);
    if(ni<0||(size_t)ni>=g_lista_nomes.size()) return {};
    return g_lista_nomes[(size_t)ni];
}

static void refresh_lista(){
    g_lista_nomes.clear();
    SendMessageW(g_list,LB_RESETCONTENT,0,0);
    std::lock_guard<std::mutex> lk(g_cfg.mtx);
    for(auto &[u,p]:g_cfg.pastas){
        bool up=g_cfg.uploads.count(u) && g_cfg.uploads.at(u);
        bool pad=g_cfg.padrao==u;
        bool sen=g_cfg.senhas.count(u) && !g_cfg.senhas.at(u).empty();
        std::string line=(pad?"★ ":"")+u;
        if(up) line+=" [upload]"; if(sen) line+=" [senha]";
        line+="  ――   "+p;
        int i=(int)SendMessageW(g_list,LB_ADDSTRING,0,(LPARAM)u2w(line).c_str());
        SendMessageW(g_list,LB_SETITEMDATA,i,(LPARAM)(INT_PTR)g_lista_nomes.size());
        g_lista_nomes.push_back(u);
    }
}

static void refresh_v(){
    if(!g_bv4||!g_bv6) return;
    wchar_t pb[16]={}; GetWindowTextW(g_eporta,pb,15);
    std::string porta=w2u(pb);
    if(!g_v4.empty()){ SetWindowTextW(g_bv4,u2w("📋 Copiar v4: http://"+g_v4+":"+porta).c_str()); ShowWindow(g_bv4,SW_SHOW); }
    else ShowWindow(g_bv4,SW_HIDE);
    if(!g_v6.empty()){ SetWindowTextW(g_bv6,u2w("📋 Copiar v6: http://["+g_v6+"]:"+porta).c_str()); ShowWindow(g_bv6,SW_SHOW); }
    else ShowWindow(g_bv6,SW_HIDE);
}

static void refresh_conn(){
    SendMessageW(g_conn,LB_RESETCONTENT,0,0);
    auto snaps=conn_snap();
    if(snaps.empty()){ SendMessageW(g_conn,LB_ADDSTRING,0,(LPARAM)L"  (nenhuma conexão ativa)"); return; }
    struct G{ std::string ip,acao; std::vector<std::string> arqs; double spd=0; int64_t bf=0,bt=0; };
    std::map<std::pair<std::string,std::string>,G> gm;
    for(auto & c:snaps){
        auto key=std::make_pair(c.ip,c.acao); auto & g=gm[key];
        g.ip=c.ip; g.acao=c.acao; g.spd+=c.speed_instant; g.bf+=c.bytes_feitos; g.bt+=c.bytes_total;
        if(!c.arquivo.empty() && std::find(g.arqs.begin(),g.arqs.end(),c.arquivo)==g.arqs.end())
        g.arqs.push_back(c.arquivo);
    }
    for(auto &[k,g]:gm){
        bool up=g.acao.find("⬆")!=std::string::npos;
        std::string pct=g.bt>0?" "+std::to_string(g.bf*100/g.bt)+"%":"";
        std::string sp; if(g.spd>=1.0){char b[24];snprintf(b,sizeof(b)," %.2f MB/s",g.spd);sp=b;}
        else if(g.spd>0){char b[24];snprintf(b,sizeof(b)," %.0f KB/s",g.spd*1024);sp=b;}
        std::string arq=g.arqs.empty()?"":g.arqs.back();
        if(up && !arq.empty()){
            SendMessageW(g_conn,LB_ADDSTRING,0,(LPARAM)u2w("   "+g.acao+"   "+g.ip+pct+sp).c_str());
            SendMessageW(g_conn,LB_ADDSTRING,0,(LPARAM)u2w("     └ "+arq).c_str());
        } else {
            SendMessageW(g_conn,LB_ADDSTRING,0,(LPARAM)u2w("   "+g.acao+"   "+g.ip+(arq.empty()?"":" "+arq)+pct+sp).c_str());
        }
    }
}

static void tray_add(HWND h){
    g_nid.cbSize=sizeof(g_nid); g_nid.hWnd=h; g_nid.uID=IDI_TRAY;
    g_nid.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP; g_nid.uCallbackMessage=WM_TRAY;
    g_nid.hIcon=(HICON)LoadIconW(GetModuleHandleW(nullptr),(LPCWSTR)MAKEINTRESOURCE(IDI_APPICON));
    wcscpy_s(g_nid.szTip,L"The Houser Server");
    Shell_NotifyIconW(NIM_ADD,&g_nid); g_tray=true;
}
static void tray_rem(){ if(g_tray) Shell_NotifyIconW(NIM_DELETE,&g_nid); g_tray=false; }
static void tray_tip(const std::wstring& t){ if(!g_tray) return; wcsncpy_s(g_nid.szTip,t.c_str(),127); Shell_NotifyIconW(NIM_MODIFY,&g_nid); }

static void do_add_pasta(bool upl){
    IFileDialog* pfd=nullptr;
    if(SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&pfd)))){
        DWORD opts=0; pfd->GetOptions(&opts);
        pfd->SetOptions(opts|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM);
        pfd->SetTitle(upl?L"Pasta de upload:":L"Selecione a pasta:");
        if(SUCCEEDED(pfd->Show(g_hwnd))){
            IShellItem* psi=nullptr;
            if(SUCCEEDED(pfd->GetResult(&psi))){
                PWSTR path=nullptr;
                if(SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH,&path))){
                    std::string p=w2u(path); CoTaskMemFree(path);
                    if(!p.empty()){
                        std::string nm=input_dlg(g_hwnd,
                        upl?"Nome para a pasta de upload:":"Nome para esta pasta:",
                        u8str(fs::path(u2w(p)).filename().u8string()));
                        if(!nm.empty()){
                            { std::lock_guard<std::mutex> lk(g_cfg.mtx);
                            g_cfg.pastas[nm]=p; g_cfg.uploads[nm]=upl; }
                            g_cfg.save(); refresh_lista();
                        }
                    }
                }
                psi->Release();
            }
        }
        pfd->Release();
    } else {
        wchar_t path[MAX_PATH]={}; BROWSEINFOW bi={};
        bi.hwndOwner=g_hwnd; bi.pszDisplayName=path;
        bi.lpszTitle=upl?L"Pasta de upload:":L"Selecione a pasta:";
        bi.ulFlags=BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE;
        LPITEMIDLIST pidl=SHBrowseForFolderW(&bi); if(!pidl) return;
        SHGetPathFromIDListW(pidl,path); CoTaskMemFree(pidl);
        std::string p=w2u(path); if(p.empty()) return;
        std::string nm=input_dlg(g_hwnd,upl?"Nome da pasta de upload:":"Nome desta pasta:",
        u8str(fs::path(u2w(p)).filename().u8string()));
        if(nm.empty()) return;
        { std::lock_guard<std::mutex> lk(g_cfg.mtx); g_cfg.pastas[nm]=p; g_cfg.uploads[nm]=upl; }
        g_cfg.save(); refresh_lista();
    }
}

static void do_add_arquivo(){
    wchar_t path[MAX_PATH]={}; OPENFILENAMEW ofn={};
    ofn.lStructSize=sizeof(ofn); ofn.hwndOwner=g_hwnd;
    ofn.lpstrFile=path; ofn.nMaxFile=MAX_PATH;
    ofn.lpstrTitle=L"Selecione o arquivo:";
    ofn.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST;
    if(!GetOpenFileNameW(&ofn)) return;
    std::string p=w2u(path);
    std::string nm=input_dlg(g_hwnd,"Nome para este arquivo:",u8str(fs::path(u2w(p)).filename().u8string()));
    if(nm.empty()) return;
    { std::lock_guard<std::mutex> lk(g_cfg.mtx); g_cfg.pastas[nm]=p; g_cfg.uploads[nm]=false; }
    g_cfg.save(); refresh_lista();
}

static void do_rename(){
    std::string nm=get_sel(); if(nm.empty()){ MessageBoxW(g_hwnd,L"Selecione um item.",L"Aviso",MB_OK); return; }
    std::string novo=input_dlg(g_hwnd,"Novo nome:",nm); if(novo.empty()||novo==nm) return;
    { std::lock_guard<std::mutex> lk(g_cfg.mtx);
    if(g_cfg.pastas.count(nm)){
        std::string pp=g_cfg.pastas[nm]; bool up=g_cfg.uploads.count(nm) && g_cfg.uploads.at(nm);
        std::string sen=g_cfg.senhas.count(nm)?g_cfg.senhas.at(nm):"";
        g_cfg.pastas.erase(nm); g_cfg.uploads.erase(nm); g_cfg.senhas.erase(nm);
        g_cfg.pastas[novo]=pp; g_cfg.uploads[novo]=up; g_cfg.senhas[novo]=sen;
        if(g_cfg.padrao==nm) g_cfg.padrao=novo;
    }
    }
    g_cfg.save(); refresh_lista();
}

static void do_remove(){
    std::string nm=get_sel(); if(nm.empty()){ MessageBoxW(g_hwnd,L"Selecione um item.",L"Aviso",MB_OK); return; }
    if(MessageBoxW(g_hwnd,u2w("Remover '"+nm+"'?").c_str(),L"Confirmar",MB_YESNO|MB_ICONQUESTION)!=IDYES) return;
    { std::lock_guard<std::mutex> lk(g_cfg.mtx);
    g_cfg.pastas.erase(nm); g_cfg.uploads.erase(nm); g_cfg.senhas.erase(nm);
    if(g_cfg.padrao==nm) g_cfg.padrao=""; }
    g_cfg.save(); refresh_lista();
}

static void do_senha(){
    std::string nm=get_sel(); if(nm.empty()){ MessageBoxW(g_hwnd,L"Selecione um item.",L"Aviso",MB_OK); return; }
    std::string sen; { std::lock_guard<std::mutex> lk(g_cfg.mtx); sen=g_cfg.senhas.count(nm)?g_cfg.senhas.at(nm):""; }
    std::string nova=input_dlg(g_hwnd,"Senha para '"+nm+"' (vazio=sem senha):",sen);
    { std::lock_guard<std::mutex> lk(g_cfg.mtx); if(nova.empty()) g_cfg.senhas.erase(nm); else g_cfg.senhas[nm]=nova; }
    g_cfg.save(); refresh_lista();
}

static void do_rm_senha(){
    std::string nm=get_sel(); if(nm.empty()){ MessageBoxW(g_hwnd,L"Selecione um item.",L"Aviso",MB_OK); return; }
    { std::lock_guard<std::mutex> lk(g_cfg.mtx); g_cfg.senhas.erase(nm); }
    g_cfg.save(); refresh_lista(); MessageBoxW(g_hwnd,L"Senha removida.",L"OK",MB_OK);
}

static void do_porta(){
    wchar_t buf[16]={}; GetWindowTextW(g_eporta,buf,15); std::string nova=w2u(buf);
    int p=std::atoi(nova.c_str());
    if(p<1||p>65535){ MessageBoxW(g_hwnd,L"Porta inválida (1-65535).",L"Erro",MB_OK|MB_ICONERROR); return; }
    g_porta=nova; { std::lock_guard<std::mutex> lk(g_cfg.mtx); g_cfg.porta=nova; } g_cfg.save();
    stop_all();
    g_t=std::thread(start_srv4,p); g_t.detach();
    g_t6=std::thread(start_srv6,p); g_t6.detach();
    refresh_v(); MessageBoxW(g_hwnd,u2w("Servidor reiniciado na porta "+nova).c_str(),L"OK",MB_OK);
}

static std::string mk_link(const std::string & ip_str, const std::string & nm){
    return "http://"+ip_str+"/?user="+url_encode(nm);
}

LRESULT CALLBACK WndProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
        case WM_CREATE:{
            g_hwnd=hwnd;
            CreateWindowExW(0,L"STATIC",L"Porta:",WS_CHILD|WS_VISIBLE,15,18,45,20,hwnd,nullptr,nullptr,nullptr);
            g_eporta=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",u2w(g_porta).c_str(),
            WS_CHILD|WS_VISIBLE|ES_NUMBER,60,15,70,22,hwnd,(HMENU)IDC_PORTA,nullptr,nullptr);
            CreateWindowExW(0,L"BUTTON",L"🔄 Atualizar Porta",WS_CHILD|WS_VISIBLE,
            138,15,140,22,hwnd,(HMENU)IDC_BTN_PORTA,nullptr,nullptr);
            g_bv4=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|WS_VISIBLE,10,40,740,22,hwnd,(HMENU)IDC_BTN_V4,nullptr,nullptr);
            g_bv6=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|WS_VISIBLE,10,65,740,22,hwnd,(HMENU)IDC_BTN_V6,nullptr,nullptr);
            CreateWindowExW(0,L"STATIC",L"Pastas / Arquivos compartilhados:",WS_CHILD|WS_VISIBLE,5,98,400,18,hwnd,nullptr,nullptr,nullptr);
            g_list=CreateWindowExW(WS_EX_CLIENTEDGE,L"LISTBOX",nullptr,
            WS_CHILD|WS_VISIBLE|WS_VSCROLL|LBS_NOTIFY,5,118,740,100,hwnd,(HMENU)IDC_LIST_PASTAS,nullptr,nullptr);
            SendMessageW(g_list,WM_SETFONT,(WPARAM)CreateFontW(16,0,0,0,400,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,DEFAULT_QUALITY,FIXED_PITCH,L"Consolas"),TRUE);
            CreateWindowExW(0,L"STATIC",L"🌐 Conexões Ativas:",WS_CHILD|WS_VISIBLE,5,221,300,18,hwnd,nullptr,nullptr,nullptr);
            g_conn=CreateWindowExW(WS_EX_CLIENTEDGE,L"LISTBOX",nullptr,
            WS_CHILD|WS_VISIBLE|WS_VSCROLL,5,241,740,120,hwnd,(HMENU)IDC_CONN_LIST,nullptr,nullptr);
            SendMessageW(g_conn,WM_SETFONT,(WPARAM)CreateFontW(14,0,0,0,400,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,DEFAULT_QUALITY,FIXED_PITCH,L"Consolas"),TRUE);
            auto mb=[&](LPCWSTR t,int id,int x,int y,int w=100){
                CreateWindowExW(0,L"BUTTON",t,WS_CHILD|WS_VISIBLE,x,y,w,28,hwnd,(HMENU)(UINT_PTR)id,nullptr,nullptr);
            };
            mb(L"📁 + Pasta",   IDC_BTN_PASTA,   5,367,95);
            mb(L"📂 + Upload",  IDC_BTN_UPLOAD, 103,367,95);
            mb(L"📄 + Arquivo", IDC_BTN_ARQUIVO,201,367,95);
            mb(L"✏ Renomear",  IDC_BTN_RENAME, 299,367,90);
            mb(L"❌ Remover",   IDC_BTN_REMOVE, 392,367,85);
            mb(L"🔒 Definir Senha",  IDC_BTN_SENHA,  5,400,130);
            mb(L"🔓 Remover Senha",  IDC_BTN_NOSSENHA,138,400,130);
            SetTimer(hwnd,IDC_TIMER_CONN,1000,nullptr);
            SetTimer(hwnd,IDC_TIMER_IP,30000,nullptr);
            DragAcceptFiles(hwnd,TRUE);
            refresh_lista(); refresh_v();
            return 0;
        }
        case WM_TIMER:
            if(wp==IDC_TIMER_CONN){
                refresh_conn();
                if(!g_v4.empty()){ auto s=conn_snap();
                std::wstring t=u2w("Houser "+g_v4+": "+g_porta+(s.empty()?"":" ("+std::to_string(s.size())+" conn)"));
                tray_tip(t); }
            }
            if(wp==IDC_TIMER_IP){
                std::thread([hwnd]() {
                    std::string v4=get_ip(false), v6r=get_ip(true);
                    g_v4=v4;
                    if(!v6r.empty() && v6r.find(':')!=std::string::npos &&
                    v6r!="::1" && v6r.substr(0,4)!="fe80") g_v6=v6r;
                    else g_v6="";
                    PostMessageW(hwnd,WM_USER+2,0,0);
                }).detach();
            }
            return 0;
        case WM_USER+2: refresh_v(); return 0;
        case WM_DROPFILES:{
            HDROP hd=(HDROP)wp; UINT n=DragQueryFileW(hd,0xFFFFFFFF,nullptr,0);
            for(UINT i=0;i<n;i++){
                wchar_t buf[MAX_PATH]={}; DragQueryFileW(hd,i,buf,MAX_PATH);
                std::string p=w2u(buf); 
                if(p.empty()||!fs::exists(u2w(p))) continue;
                std::string nm = u8str(fs::path(u2w(p)).filename().u8string()); 
                if(nm.empty()) nm="Item";
                { std::lock_guard<std::mutex> lk(g_cfg.mtx); g_cfg.pastas[nm]=p; g_cfg.uploads[nm]=false; }
                g_cfg.save();
            }
            DragFinish(hd); refresh_lista(); return 0;
        }
        case WM_COMMAND:
            switch(LOWORD(wp)){
                case IDC_BTN_PORTA:   do_porta(); break;
                case IDC_BTN_V4: if(!g_v4.empty()){ wchar_t pb[16]={}; GetWindowTextW(g_eporta,pb,15); clip("http://"+g_v4+":"+w2u(pb)); MessageBoxW(hwnd,L"Link IPv4 copiado!",L"OK",MB_OK); } break;
                case IDC_BTN_V6: if(!g_v6.empty()){ wchar_t pb[16]={}; GetWindowTextW(g_eporta,pb,15); clip("http://["+g_v6+"]:"+w2u(pb)); MessageBoxW(hwnd,L"Link IPv6 copiado!",L"OK",MB_OK); } break;
                case IDC_BTN_PASTA:  do_add_pasta(false); break;
                case IDC_BTN_UPLOAD: do_add_pasta(true);  break;
                case IDC_BTN_ARQUIVO:do_add_arquivo(); break;
                case IDC_BTN_RENAME: do_rename(); break;
                case IDC_BTN_REMOVE: do_remove(); break;
                case IDC_BTN_SENHA:  do_senha(); break;
                case IDC_BTN_NOSSENHA: do_rm_senha(); break;
                case IDC_LIST_PASTAS:
                    if(HIWORD(wp)==LBN_DBLCLK){
                        std::string nm=get_sel();
                        if(!nm.empty() && !g_v4.empty()){
                            wchar_t pb[16]={}; GetWindowTextW(g_eporta,pb,15);
                            std::string lnk=mk_link(g_v4+":"+w2u(pb),nm);
                            clip(lnk); MessageBoxW(hwnd,u2w("Link copiado:\n"+lnk).c_str(),L"OK",MB_OK);
                        }
                    }
                    break;
                case IDM_CTX_CPV4:{ std::string nm=get_sel(); if(!nm.empty() && !g_v4.empty()){ wchar_t pb[16]={}; GetWindowTextW(g_eporta,pb,15); clip(mk_link(g_v4+":"+w2u(pb),nm)); MessageBoxW(hwnd,L"Link IPv4 copiado!",L"OK",MB_OK); } } break;
                case IDM_CTX_CPV6:{ std::string nm=get_sel(); if(!nm.empty() && !g_v6.empty()){ wchar_t pb[16]={}; GetWindowTextW(g_eporta,pb,15); clip(mk_link("["+g_v6+"]:"+w2u(pb),nm)); MessageBoxW(hwnd,L"Link IPv6 copiado!",L"OK",MB_OK); } } break;
                case IDM_CTX_PADRAO:{ std::string nm=get_sel(); if(!nm.empty()){ { std::lock_guard<std::mutex> lk(g_cfg.mtx); g_cfg.padrao=nm; } g_cfg.save(); refresh_lista(); } } break;
                case IDM_CTX_RMPADRAO:{ std::lock_guard<std::mutex> lk(g_cfg.mtx); g_cfg.padrao=""; } g_cfg.save(); refresh_lista(); break;
                case IDM_TRAY_ABRIR: ShowWindow(hwnd,SW_RESTORE); SetForegroundWindow(hwnd); break;
                case IDM_TRAY_SAIR:  DestroyWindow(hwnd); break;
            }
            return 0;
        case WM_CONTEXTMENU:
            if((HWND)wp==g_list){
                HMENU hm=CreatePopupMenu();
                AppendMenuW(hm,g_v4.empty()?MF_GRAYED:MF_STRING,IDM_CTX_CPV4,L"📋 Copiar link IPv4");
                AppendMenuW(hm,g_v6.empty()?MF_GRAYED:MF_STRING,IDM_CTX_CPV6,L"📋 Copiar link IPv6");
                AppendMenuW(hm,MF_SEPARATOR,0,nullptr);
                AppendMenuW(hm,MF_STRING,IDM_CTX_PADRAO,  L"★ Definir como Padrão");
                AppendMenuW(hm,MF_STRING,IDM_CTX_RMPADRAO,L"✕ Remover Padrão");
                int cmd=TrackPopupMenu(hm,TPM_RETURNCMD|TPM_RIGHTBUTTON,LOWORD(lp),HIWORD(lp),0,hwnd,nullptr);
                DestroyMenu(hm); if(cmd) SendMessageW(hwnd,WM_COMMAND,cmd,0);
            }
            return 0;
        case WM_TRAY:
            if(lp==WM_RBUTTONUP||lp==WM_CONTEXTMENU){
                POINT pt; GetCursorPos(&pt);
                HMENU hm=CreatePopupMenu();
                AppendMenuW(hm,MF_STRING,IDM_TRAY_ABRIR,L"Abrir");
                AppendMenuW(hm,MF_STRING,IDM_TRAY_SAIR,L"Sair");
                SetForegroundWindow(hwnd);
                TrackPopupMenu(hm,TPM_BOTTOMALIGN|TPM_LEFTALIGN,pt.x,pt.y,0,hwnd,nullptr);
                DestroyMenu(hm);
            } else if(lp==WM_LBUTTONDBLCLK){ ShowWindow(hwnd,SW_RESTORE); SetForegroundWindow(hwnd); }
            return 0;
        case WM_SIZE:    if(wp==SIZE_MINIMIZED){ ShowWindow(hwnd,SW_HIDE); tray_add(hwnd); } return 0;
        case WM_CLOSE:   ShowWindow(hwnd,SW_HIDE); tray_add(hwnd); return 0;
        case WM_DESTROY: tray_rem(); KillTimer(hwnd,IDC_TIMER_CONN); KillTimer(hwnd,IDC_TIMER_IP); stop_all(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

int WINAPI WinMain(HINSTANCE hInst,HINSTANCE,LPSTR,int nShow){
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
    g_cfg.load(); g_porta=g_cfg.porta;
    std::thread([]{
        g_v4=get_ip(false); std::string v6r=get_ip(true);
        if(!v6r.empty() && v6r.find(':')!=std::string::npos &&
        v6r!="::1" && v6r.substr(0,4)!="fe80") g_v6=v6r;
        if(g_hwnd) PostMessageW(g_hwnd,WM_USER+2,0,0);
    }).detach();
    int porta=std::atoi(g_porta.c_str());
    if(porta<1||porta>65535) porta=27015;
    g_t=std::thread(start_srv4,porta); g_t.detach();
    g_t6=std::thread(start_srv6,porta); g_t6.detach();
    WNDCLASSEXW wc={};
    wc.cbSize=sizeof(wc); wc.style=CS_HREDRAW|CS_VREDRAW;
    wc.lpfnWndProc=WndProc; wc.hInstance=hInst;
    wc.hIcon  =LoadIconW(GetModuleHandleW(nullptr),(LPCWSTR)MAKEINTRESOURCE(IDI_APPICON));
    wc.hIconSm=LoadIconW(GetModuleHandleW(nullptr),(LPCWSTR)MAKEINTRESOURCE(IDI_APPICON));
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.hbrBackground=(HBRUSH)(COLOR_BTNFACE+1);
    wc.lpszClassName=L"HouserServerWnd";
    RegisterClassExW(&wc);
    g_hwnd=CreateWindowExW(0,L"HouserServerWnd",L"The Houser Server",
    WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,
    CW_USEDEFAULT,CW_USEDEFAULT,760,480,nullptr,nullptr,hInst,nullptr);
    ShowWindow(g_hwnd,nShow); UpdateWindow(g_hwnd);
    DragAcceptFiles(g_hwnd,TRUE);
    MSG msg;
    while(GetMessageW(&msg,nullptr,0,0)){
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    CoUninitialize(); return 0;
}