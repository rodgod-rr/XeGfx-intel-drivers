// c++ -std=c++17 g15/teste_guarda.cpp -o /tmp/tg && /tmp/tg     (sequencias de boots contra a guarda da tela)
#include <cstdio>
#include <cstring>
#include "../kexts/XeGfxIntelFB/xifb_guard.h"
// b = a partida cai antes de 120 s; o = dura; devolve L (ligada) ou d (recusada) por boot
static bool caso(const char *boots, const char *quer, unsigned n = 0) {
    char r[64]; int k = 0;
    for (const char *p = boots; *p; p++) {
        if (xifbGuardOff(n)) { r[k++] = 'd'; if (*p == 'o') n = xifbGuardAfterQuietBoot(n); }
        else { r[k++] = 'L'; n = xifbGuardAfterStart(n) & 0xff; if (*p == 'o') n = 0; }
    }
    r[k] = 0; const bool ok = !strcmp(r, quer); printf("%s %-10s %-10s quer %s\n", ok ? "ok  " : "ERRO", boots, r, quer); return ok;
}
int main() {
    bool ok = caso("ooo", "LLL") && caso("bobo", "LLLL") && caso("bbo", "LLd")
            && caso("bboooo", "LLdLLL")            // nova chance que funciona: volta ao normal
            && caso("bbobooo", "LLdLddd")          // nova chance que falha: fica desligada
            && caso("bbbbo", "LLddd")              // boot recusado que tambem cai nao da nova chance
            && caso("bboobbo", "LLdLLLd")          // depois de um boot bom, tudo recomeca
            && caso("oo", "dL", 2) && caso("ooo", "ddd", 0x82) && caso("oo", "dL", 127);
    puts(ok ? "tudo certo" : "FALHOU"); return !ok;
}
