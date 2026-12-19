/* 由 明语言 C 后端 生成（V5.0 重做·补件夜）——可独立编译运行 */

/* ===== 明值运行时（C 后端自带） ===== */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
typedef struct { double *数; long long 长, 容; } 明列;
typedef struct { char **键; double *值; long long n; } 明典;
typedef struct 明闭 明闭;
typedef struct { int 型; double 数; char *串; 明列 *列; 明典 *典; 明闭 *闭; } 明值;   /* 0数 1串 2列 3典 4闭 */
struct 明闭 {   /* V5.0 补件夜二：嵌套函数闭包（环境快照=值复制，与真机 V4.8 同源语义） */
    明值 (*函)(void *env, 明值 甲参, 明值 乙参, 明值 丙参);   /* 统一三参满填（少参哑填——argc>3 下一环） */
    void *env;
};
static 明值 明_闭值(明闭 *c) { 明值 v; v.型=4; v.闭=c; v.数=0; v.串=0; v.列=0; v.典=0; return v; }
static 明值 明_调(明值 闭, 明值 甲, 明值 乙, 明值 丙) { return 闭.闭->函(闭.闭->env, 甲, 乙, 丙); }
static 明值 明_数(double x) { 明值 v; v.型=0; v.数=x; v.串=0; v.列=0; v.典=0; v.闭=0; return v; }
static 明值 明_串(const char *s) { 明值 v; v.型=1; v.串=strdup(s?s:""); v.数=0; v.列=0; v.典=0; v.闭=0; return v; }
static 明值 明_真值(int b) { return 明_数(b?1.0:0.0); }
static 明列 *明_新列(long long 容) { 明列 *L=malloc(sizeof(明列)); L->长=0; L->容=容>0?容:8; L->数=calloc((size_t)L->容,sizeof(double)); return L; }
static 明值 明_列值(明列 *L) { 明值 v; v.型=2; v.列=L; v.数=0; v.串=0; v.典=0; v.闭=0; return v; }
static void 明_列推(明列 *L, double x) { if (L->长>=L->容) { L->容*=2; L->数=realloc(L->数,(size_t)L->容*sizeof(double)); } L->数[L->长++]=x; }
static 明值 明_典值(明典 *D) { 明值 v; v.型=3; v.典=D; v.数=0; v.串=0; v.列=0; v.闭=0; return v; }
static int 明_真(明值 v) {
    if (v.型==0) return v.数 != 0.0;
    if (v.型==1) return v.串 && v.串[0];
    if (v.型==2) return v.列 && v.列->长 > 0;
    if (v.型==3) return v.典 && v.典->n > 0;
    if (v.型==4) return 1;
    return 0;
}
static void 明_打(明值 v) {
    if (v.型==1) printf("%s\n", v.串 ? v.串 : "");
    else if (v.型==2) { printf("["); for (long long k=0;k<v.列->长;k++) printf("%s%.15g", k?", ":"", v.列->数[k]); printf("]\n"); }
    else if (v.型==3) { printf("{"); for (long long k=0;k<v.典->n;k++) printf("%s\"%s\": %.15g", k?", ":"", v.典->键[k], v.典->值[k]); printf("}\n"); }
    else if (v.型==4) printf("<闭包>\n");
    else printf("%.15g\n", v.数);
}
static double 明_取数(明值 v) { if (v.型==0) return v.数; if (v.型==1) return atof(v.串); return 0; }
static 明值 明_加(明值 a, 明值 b) {
    if (a.型==1 && b.型==1) { char *s=malloc(strlen(a.串)+strlen(b.串)+1); strcpy(s,a.串); strcat(s,b.串); 明值 v=明_串(s); free(s); return v; }
    if (a.型==1 && b.型==0) { char t[32]; snprintf(t,sizeof t,"%.15g",b.数); char *s=malloc(strlen(a.串)+32); strcpy(s,a.串); strcat(s,t); 明值 v=明_串(s); free(s); return v; }
    return 明_数(明_取数(a) + 明_取数(b));
}
static 明值 明_减(明值 a, 明值 b) { return 明_数(明_取数(a) - 明_取数(b)); }
static 明值 明_乘(明值 a, 明值 b) { return 明_数(明_取数(a) * 明_取数(b)); }
static 明值 明_除(明值 a, 明值 b) { return 明_数(明_取数(a) / 明_取数(b)); }
static 明值 明_整除(明值 a, 明值 b) { return 明_数(floor(明_取数(a) / 明_取数(b))); }
static 明值 明_模(明值 a, 明值 b) { return 明_数(fmod(明_取数(a), 明_取数(b))); }
static 明值 明_幂(明值 a, 明值 b) { return 明_数(pow(明_取数(a), 明_取数(b))); }
static 明值 明_负(明值 a) { return 明_数(-明_取数(a)); }
static 明值 明_非(明值 a) { return 明_真值(!明_真(a)); }
static 明值 明_等(明值 a, 明值 b) {
    if (a.型==1 && b.型==1) return 明_真值(strcmp(a.串,b.串)==0);
    return 明_真值(明_取数(a) == 明_取数(b));
}
static 明值 明_不等(明值 a, 明值 b) { return 明_真值(!明_真(明_等(a,b))); }
static 明值 明_小(明值 a, 明值 b) {
    if (a.型==1 && b.型==1) return 明_真值(strcmp(a.串,b.串)<0);
    return 明_真值(明_取数(a) < 明_取数(b));
}
static 明值 明_大(明值 a, 明值 b) { return 明_真值(明_取数(a) > 明_取数(b)); }
static 明值 明_小等(明值 a, 明值 b) { return 明_真值(!明_真(明_大(a,b))); }
static 明值 明_大等(明值 a, 明值 b) { return 明_真值(!明_真(明_小(a,b))); }
static 明值 明_且(明值 a, 明值 b) { return 明_真值(明_真(a) && 明_真(b)); }
static 明值 明_或(明值 a, 明值 b) { return 明_真值(明_真(a) || 明_真(b)); }
#define 明_若选(c, a, b) (明_真(c) ? (a) : (b))   /* 宏=惰性!!（函数版参数急切求值——递归基例失效即栈溢出） */
static 明值 明_退(明值 v) { return v; }
static 明值 明_长度(明值 v) {
    if (v.型==1) {   /* UTF-8 码点数（真机按字符不按字节） */
        long long n = 0;
        for (const unsigned char *p = (const unsigned char *)v.串; *p; p++)
            if ((*p & 0xC0) != 0x80) n++;
        return 明_数((double)n);
    }
    if (v.型==2) return 明_数((double)v.列->长);
    return 明_数(0.0);
}
static 明值 明_取(明值 容, 明值 标) {
    if (容.型==2) return 明_数(容.列->数[(long long)标.数]);
    if (容.型==3) { for (long long k=0;k<容.典->n;k++) if (strcmp(容.典->键[k],标.串)==0) return 明_数(容.典->值[k]); return 明_数(0.0); }
    if (容.型==1) { long long i=(long long)标.数; return 明_数(容.串[i]>=0?atof(容.串+i):0.0); }
    return 明_数(0.0);
}
static 明值 明_存(明值 容, 明值 标, 明值 值) {
    if (容.型==2) { 明列 *L=容.列; long long i=(long long)标.数; if (i>=0 && i<L->长) L->数[i]=明_取数(值); return 值; }
    return 值;
}
static 明值 明_入栈(明值 容, 明值 值) { if (容.型==2) 明_列推(容.列, 明_取数(值)); return 值; }
static void 明_典置(明典 *D, 明值 键, double 值) {
    for (long long k=0;k<D->n;k++) if (strcmp(D->键[k], 键.串?键.串:"")==0) { D->值[k]=值; return; }
    D->键 = realloc(D->键, (size_t)(D->n+1)*sizeof(char*));
    D->值 = realloc(D->值, (size_t)(D->n+1)*sizeof(double));
    D->键[D->n] = strdup(键.串?键.串:""); D->值[D->n] = 值; D->n++;
}
static 明值 明_出栈(明值 容) { if (容.型==2 && 容.列->长>0) return 明_数(容.列->数[--容.列->长]); return 明_数(0.0); }

/* ===== 程序 ===== */
static 明值 g_甲 = {0, 0, 0, 0, 0};
static 明值 g_乙 = {0, 0, 0, 0, 0};
static 明值 g_数 = {0, 0, 0, 0, 0};
static 明值 g_丁 = {0, 0, 0, 0, 0};

static 明值 F_阶乘(明值);
static 明值 F_外(明值);

static 明值 F_阶乘(明值 v_数) {
    return 明_若选(明_小等(v_数, 明_数(1.0)), 明_数(1.0), 明_乘(v_数, F_阶乘(明_减(v_数, 明_数(1.0)))));
}

struct 环_外_内 { 明值 cap_甲; };
static 明值 F_外_内(void *_env, 明值 _甲参, 明值 _乙参, 明值 _丙参) {
    struct 环_外_内 *e = (void *)_env;
    明值 v_乙 = _甲参;
    return 明_退(明_加(e->cap_甲, v_乙));
    return 明_数(0.0);
}

static 明值 F_外(明值 v_甲) {
    明值 v_内 = 明_数(0.0);
    struct 环_外_内 *_e_内 = malloc(sizeof(struct 环_外_内));
    _e_内->cap_甲 = v_甲;
    明闭 *_c_内 = malloc(sizeof(明闭));
    _c_内->函 = F_外_内; _c_内->env = _e_内;
    v_内 = 明_闭值(_c_内);
    return 明_退(明_调(v_内, 明_数(10.0), 明_数(0.0), 明_数(0.0)));
    return 明_数(0.0);
}

int main(void) {
    明_打(明_数(120.0));
    明_打(F_外(明_数(5.0)));
    (g_甲 = ({ 明列 *_L = 明_新列(8); 明_列推(_L, 明_取数(明_数(1.0))); 明_列推(_L, 明_取数(明_数(2.0))); 明_列推(_L, 明_取数(明_数(3.0))); 明_列值(_L); }));
    明_入栈(g_甲, 明_数(4.0));
    g_甲;
    明_打(明_长度(g_甲));
    (g_乙 = 明_数(0.0));
    {
        明值 _遍容 = g_甲;
        明列 *_遍源 = _遍容.列;
        long long _遍号;
        for (_遍号 = 0; _遍源 && _遍号 < _遍源->长; _遍号++) {
            g_数 = 明_数(_遍源->数[_遍号]);
            (g_乙 = 明_加(g_乙, g_数));
        }
    }
    明_打(g_乙);
    (g_丁 = 明_串("明语言"));
    明_打(g_丁);
    return 0;
}
