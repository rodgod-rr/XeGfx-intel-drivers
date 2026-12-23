// Faz um programa NOSSO usar outro binario do plugin, sem instalar: carrega $PLUGIN antes de tudo; no fim diz a memoria do processo.
//   clang -O1 -dynamiclib g15/medir/usa-plugin.c -o out/usa-plugin.dylib
//   DYLD_INSERT_LIBRARIES=out/usa-plugin.dylib PLUGIN=<binario> NVMTL_PROCESS_ENV=1 NVMTL_SMALL_START=0|1 out/zoom-passos 1
#include <dlfcn.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
static void fim(void) { task_vm_info_data_t i; mach_msg_type_number_t n = TASK_VM_INFO_COUNT; task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&i, &n);
    fprintf(stderr, "MEMORIA %.0f MB (pico %.0f)\n", i.phys_footprint / 1048576.0, i.ledger_phys_footprint_peak / 1048576.0); }
__attribute__((constructor)) static void ini(void) { const char *p = getenv("PLUGIN"); if (p && !dlopen(p, RTLD_NOW | RTLD_GLOBAL)) { fprintf(stderr, "PLUGIN: %s\n", dlerror()); exit(9); } atexit(fim); }
