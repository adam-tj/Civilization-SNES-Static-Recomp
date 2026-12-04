/* Jump city list: source-proved open-bus read (C3:B59C / C3:B5D9).

   The C1:6CF7-C1:6F40 DMA routine leaves $020F = $16. The Jump list then
   reads word[$020E] = $1600 as its table offset and indexes LDA $0106,Y
   into the unmapped $2200-$3FFF window. Hardware returns the open-bus byte
   ($01, the operand high byte), so the list works. Regression for the
   "Static bus read reached an unsupported/unproved address" stop at
   C3:B59C. */
#include "civilization_internal.h"
#include "civilization_generated_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(condition)                                                      \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static int load_file(const char *path, uint8_t **data, size_t *size) {
    FILE *file = fopen(path, "rb");
    long length;
    if (!file) return 0;
    if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return 0;
    }
    *data = (uint8_t *)malloc((size_t)length);
    if (!*data || fread(*data, 1u, (size_t)length, file) != (size_t)length) {
        free(*data);
        fclose(file);
        return 0;
    }
    fclose(file);
    *size = (size_t)length;
    return 1;
}

static CivRecomp *new_core(const uint8_t *rom, size_t rom_size) {
    char error[256];
    CivRecomp *core = (CivRecomp *)calloc(1u, sizeof(*core));
    if (!core) return NULL;
    civ_reset(core);
    if (!civ_attach_verified_rom(core, rom, rom_size, error, sizeof(error))) {
        fprintf(stderr, "ROM rejected: %s\n", error);
        free(core);
        return NULL;
    }
    return core;
}

/* Run the list-entry routine C3:B592 exactly as the C3:B55F JSR calls it
   (E0 M0 X0, Y = loop index), with the stale counter in $020F. */
static void list_entry_routine_reads_open_bus(const uint8_t *rom, size_t rom_size) {
    const uint16_t stack = 0x01F0u;
    const uint16_t return_pc = 0xB562u; /* JSR at C3:B55F pushes $B561 */
    unsigned steps = 0u;
    CivRecomp *core = new_core(rom, rom_size);
    CHECK(core != NULL);
    if (!core) return;
    core->wram[0x020Eu] = 0x00u;
    core->wram[0x020Fu] = 0x16u;
    core->wram[stack] = 0xB5u;                  /* return address high */
    core->wram[(uint16_t)(stack - 1u)] = 0x61u; /* return address low  */
    core->cpu.e = 0u;
    core->cpu.p = 0x00u;
    core->cpu.pbr = 0xC3u;
    core->cpu.pc = 0xB592u;
    core->cpu.dbr = 0x00u;
    core->cpu.d = 0x0000u;
    core->cpu.s = (uint16_t)(stack - 2u);
    core->cpu.x = 0x0000u;
    core->cpu.y = 0x0000u;
    while (steps < 200u && !(core->cpu.pbr == 0xC3u && core->cpu.pc == return_pc)) {
        if (!civ_generated_core_step(core) || core->failed) break;
        ++steps;
    }
    if (core->failed)
        fprintf(stderr, "stopped at %s: %s\n", core->frontier_address,
                core->frontier_reason);
    CHECK(!core->failed);
    CHECK(core->cpu.pbr == 0xC3u && core->cpu.pc == return_pc);
    /* TAX of the open-bus word: both bytes read back $01. */
    CHECK(core->cpu.x == 0x0101u);
    CHECK(core->cpu.s == stack);
    free(core);
}

static void open_bus_is_limited_to_proved_sites(const uint8_t *rom, size_t rom_size) {
    static const uint16_t proved_sites[] = {0xB59Cu, 0xB5D9u};
    uint8_t value = 0xEEu;
    size_t n;
    CivRecomp *core;

    for (n = 0u; n < sizeof(proved_sites) / sizeof(proved_sites[0]); ++n) {
        core = new_core(rom, rom_size);
        CHECK(core != NULL);
        if (!core) return;
        core->cpu.pbr = 0xC3u;
        core->cpu.pc = proved_sites[n];
        value = 0xEEu;
        CHECK(civ_bus_read8(core, 0x002D06u, &value) == 1 && value == 0x01u);
        CHECK(civ_bus_read8(core, 0x803FFEu, &value) == 1 && value == 0x01u);
        CHECK(!core->failed);
        free(core);
    }

    /* Same unmapped address from any other instruction still fails closed. */
    core = new_core(rom, rom_size);
    CHECK(core != NULL);
    if (!core) return;
    core->cpu.pbr = 0xC3u;
    core->cpu.pc = 0xB5A2u;
    CHECK(civ_bus_read8(core, 0x002D06u, &value) == 0);
    CHECK(core->failed);
    free(core);

    /* A proved site may not read outside the unmapped window ($4000+ I/O). */
    core = new_core(rom, rom_size);
    CHECK(core != NULL);
    if (!core) return;
    core->cpu.pbr = 0xC3u;
    core->cpu.pc = 0xB59Cu;
    CHECK(civ_bus_read8(core, 0x004100u, &value) == 0);
    CHECK(core->failed);
    free(core);
}

int main(int argc, char **argv) {
    uint8_t *rom = NULL;
    size_t rom_size = 0u;
    if (argc != 2 || !load_file(argv[1], &rom, &rom_size)) {
        fprintf(stderr, "usage: %s ROM\n", argv[0]);
        return 2;
    }
    list_entry_routine_reads_open_bus(rom, rom_size);
    open_bus_is_limited_to_proved_sites(rom, rom_size);
    free(rom);
    if (failures) return 1;
    puts("PASS jump list open-bus read at C3:B59C/C3:B5D9 is proved and bounded");
    return 0;
}
