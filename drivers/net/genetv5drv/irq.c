#include "genet.h"

void GenetIrqEnable(uint32_t bits) { g_genet.intrl2_0->mask_clear = bits; }

void GenetIrqDisable(uint32_t bits) { g_genet.intrl2_0->mask_set = bits; }

uint32_t GenetIrqAck(void)
{
    uint32_t stat = g_genet.intrl2_0->stat & ~g_genet.intrl2_0->mask_status;
    g_genet.intrl2_0->clear = stat;
    g_genet.irqs++;
    return stat;
}
