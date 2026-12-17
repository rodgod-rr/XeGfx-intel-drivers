#!/bin/bash
# Le a mesma lista de registradores de tela e energia no boot do XeGfx (debug.xefb_reg) e no boot diario com o WEX
# (debug.g15reg), so leitura e sem sudo, para comparar os dois. Saida: offset, nome, valor (hex).
#   bash g15/medir/regs.sh > arquivo.txt
# Comparar: diff <(cut -c1-40 wex.txt) <(cut -c1-40 xegfx.txt)   ou   bash g15/medir/regs.sh compara wex.txt xegfx.txt
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
if [ "${1:-}" = compara ]; then
  join -j1 <(grep '^0x' "$2" | awk '{print $1, $2, $3}' | sort) <(grep '^0x' "$3" | awk '{print $1, $3}' | sort) |
    awk '$3 != $4 {printf "%-9s %-26s %s  %s\n", $1, $2, $3, $4}' | sort; exit; fi
if sysctl -n debug.xefb_reg >/dev/null 2>&1; then S=debug.xefb_reg; B=XeGfx
elif sysctl -n debug.g15reg >/dev/null 2>&1; then S=debug.g15reg; B=WEX
else echo "nem debug.xefb_reg (XeGfx) nem debug.g15reg (WEX) neste boot"; exit 1; fi
lista='
0x42000 FUSE_STATUS
0x42080 CHICKEN_PAR1_1
0x42084 CHICKEN_MISC_2
0x420c0 CHICKEN_TRANS_A
0x43208 FBC_CTL
0x44030 TBT_HOTPLUG_CTL
0x44038 TC_HOTPLUG_CTL
0x44200 DISPLAY_INT_CTL
0x44404 DE_PIPE_A_IMR
0x4440c DE_PIPE_A_IER
0x44444 DE_PORT_IMR
0x4444c DE_PORT_IER
0x44464 DE_MISC_IMR
0x4446c DE_MISC_IER
0x44474 DE_HPD_IMR
0x4438c MBUS_CTL
0x44fe8 DBUF_CTL_S1
0x45000 ARB_CTL
0x45004 ARB_CTL2
0x45008 DBUF_CTL_S0
0x45038 MBUS_ABOX_CTL
0x45048 MBUS_ABOX1_CTL
0x4504c MBUS_ABOX2_CTL
0x45270 WM_LINETIME_A
0x45400 PWR_WELL_CTL_BIOS
0x45404 PWR_WELL_CTL_DRIVER
0x45408 PWR_WELL_CTL_KVMR
0x4540c PWR_WELL_CTL_DEBUG
0x45440 PWR_WELL_AUX_BIOS
0x45444 PWR_WELL_AUX_DRIVER
0x45450 PWR_WELL_DDI_BIOS
0x45454 PWR_WELL_DDI_DRIVER
0x45504 DC_STATE_EN
0x45520 DC_STATE_DEBUG
0x46000 CDCLK_CTL
0x46010 DPLL0_ENABLE
0x46014 DPLL1_ENABLE
0x46070 CDCLK_PLL_ENABLE
0x46408 NDE_RSTWRN_OPT
0x46430 CHICKEN_DCPR_1
0x46434 CHICKEN_DCPR_2
0x46438 CHICKEN_DCPR_3
0x46530 CLKGATE_DIS_0
0x60400 TRANS_DDI_FUNC_A
0x60800 PSR_CTL_EDP
0x60840 PSR_STATUS_EDP
0x6001c PIPESRC_A
0x64000 DDI_BUF_CTL_A
0x64040 DP_TP_CTL_A
0x64c00 PHY_MISC_A
0x68180 PS_CTRL_A1
0x6d000 DE_PLL_CTL
0x70008 TRANSCONF_A
0x70030 PIPE_MISC_A
0x70038 PIPE_CHICKEN_A
0x7003c MBUS_DBOX_CTL_A
0x70080 CUR_CTL_A
0x7017c CUR_BUF_A
0x70180 PLANE_CTL_1_A
0x7019c PLANE_SURF_1_A
0x70240 PLANE_WM_1_A_0
0x70244 PLANE_WM_1_A_1
0x70248 PLANE_WM_1_A_2
0x7024c PLANE_WM_1_A_3
0x70250 PLANE_WM_1_A_4
0x70254 PLANE_WM_1_A_5
0x70258 PLANE_WM_1_A_6
0x7025c PLANE_WM_1_A_7
0x70268 PLANE_WM_TRANS_1_A
0x7027c PLANE_BUF_1_A
0x8f004 DMC_HTP_0
0x8f034 DMC_EVT_CTL_0
0x8f038 DMC_EVT_CTL_1
0x8f03c DMC_EVT_CTL_2
0x8f074 DMC_SSP_BASE
0x101038 CLKREQ_POLICY
0x101084 DMC_DC5_COUNT
0x101088 DMC_DC6_COUNT
0x101090 DMC_DEBUG3
0x162100 COMBO_COMP_DW0_A
0xc2000 SOUTH_CHICKEN1
0xc2004 SOUTH_CHICKEN2
0xc2014 SFUSE_STRAP
0xc2020 SOUTH_DSPCLK_GATE
0xc4004 SDE_IMR
0xc400c SDE_IER
0xc4030 SHOTPLUG_CTL_DDI
0xc4034 SHOTPLUG_CTL_TC
0xc7200 PP_STATUS
0xc7204 PP_CONTROL
0xc8250 BLC_PWM_PCH_CTL1
0xc8254 BLC_PWM_PCH_CTL2
'
echo "# $B $(date '+%d/%m %H:%M:%S') up $(uptime | sed 's/.*up \([^,]*\),.*/\1/') via $S"
while read -r a n; do [ -n "$a" ] || continue
  sysctl -w "$S=$((a))" >/dev/null 2>&1 || { printf '%-9s %-26s erro\n' "$a" "$n"; continue; }
  v=$(sysctl -n "$S"); printf '%-9s %-26s %08x\n' "$a" "$n" $((v & 0xffffffff))
done <<< "$lista"
