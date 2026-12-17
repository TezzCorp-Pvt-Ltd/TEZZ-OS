/* Hosted test. No hardware access. Optionally pass a raw Latitude 5480
 * DSDT to verify the exact firmware layout before testing transactions. */
#include <assert.h>
#include <stdio.h>
#include "../drivers/power_ec.c"

static int state, command_count, requested, signal_count, stall, clock_ticks;
static int simulate_pack, presence, bank, writes, write_command, pause_write, event_bits;
static uint32_t lock;
static int busy_polls, delay_polls;

int64_t ABI sys_rdtsc(void) { return clock_ticks += 10000; }
int64_t ABI sys_inb(int64_t port) {
    if (port == DATA) {
        assert(state == 2);
        state = 0;
        if (simulate_pack) {
            if (requested == 6) return presence;
            assert(requested != 3); /* EC03 is not a readable bank ID. */
            if (requested == 0x1e) return 136;
            if (requested == 0x1f) return 19;
            if (!bank) return 0;
            if (requested == 0x14) return 136;
            if (requested == 0x15) return 44;
        }
        return 91;
    }
    assert(port == COMMAND);
    if (stall && state != 0) return 2;
    if (pause_write && state == pause_write) return 2;
    if (busy_polls > 0) {
        --busy_polls;
        return 2; /* Dell EC input buffer full */
    }
    if (state == 5) state = 0;
    return (state == 2) | event_bits;
}
int64_t ABI sys_outb(int64_t port, int64_t value) {
    assert(lock & 2u);
    if (port == COMMAND) {
        assert(!state && (value == 0x80 || value == 0x81));
        if (value == 0x81) {
            assert(simulate_pack && presence == 2);
            ++write_command;
            state = 3;
        } else state = 1;
        ++command_count;
    } else if (state == 3) {
        assert(port == DATA && value == 3);
        state = 4;
    } else if (state == 4) {
        assert(port == DATA && value == 1);
        bank = 1;
        ++writes;
        state = 5;
    } else {
        assert(port == DATA && state == 1);
        state = 2;
        requested = (int)value;
        if (!simulate_pack) lock |= 1;
    }
    if (state >= 3) busy_polls = delay_polls;
    return 0;
}
int64_t ABI sys_inw(int64_t port) { assert(port == PM1_CNT); return 1; }
int64_t ABI sys_outw(int64_t port, int64_t value) {
    assert(port == PM1_CNT && value == 5 && lock == 0);
    ++signal_count;
    return 0;
}

int main(int argc, char **argv) {
    static unsigned char table[524288];
    assert(power_ec_start(table, sizeof(table), &lock,2000000) == 0);
    assert(power_ec_read(0) == -1 && command_count == 0);
    assert(power_ec_read(1) == -1 && command_count == 0);
    if (argc == 2) {
        FILE *f = fopen(argv[1],"rb");
        assert(f);
        size_t size = fread(table,1,sizeof(table),f);
        fclose(f);
        int match = (int)power_ec_start(table,size,&lock,2000000);
        printf("Latitude DSDT layout mask %02x\n",match);
        assert(match == 127);
        size_t i = 0;
        while (i+12 < size && !same(table+i,"\xa0\x0b\x93\x68\x0a\x03\x70\x69" "EC03",12)) ++i;
        assert(i+12 < size);
        table[i+11] = '4';
        assert(power_ec_start(table,size,&lock,2000000) != 127);
        assert(power_ec_read(1) == -1 && !command_count);
        table[i+11] = '3';
        table[16] = 0;
        assert(!power_ec_start(table,size,&lock,2000000));
        assert(power_ec_read(0) == -1);
    }
    global_lock = &lock;
    assert(power_ec_read(-1) == -1 && power_ec_read(16) == -1);
    lock = 2;
    assert(power_ec_read(1) == -2 && lock == 2 && !command_count);
    lock = 0;
    state = 2;
    assert(power_ec_read(2) == -3 && state == 2 && !lock && !command_count);
    state = 0;
    assert(power_ec_read(4) == 91 && requested == 0x16);
    assert(!lock && signal_count == 1);
    assert(power_ec_read(6) == 91 && requested == 0x1e);
    assert(!lock && signal_count == 2);
    clock_ticks = 0;
    stall = 1;
    assert(power_ec_read(0) == -4 && !lock && command_count == 3);
    assert(clock_ticks >= 8000000 && clock_ticks < 8200000);
    assert(power_ec_status() == 2);
    clock_ticks = 0;
    assert(power_ec_read(0) == -3 && command_count == 3 && !lock);
    stall = 0;
    state = 2;
    clock_ticks = 0;
    assert(power_ec_read(0) == 91 && command_count == 4 && requested == 6 && !lock);
    simulate_pack = 1;
    assert(power_ec_read(1) == -10 && !lock);
    presence = 10;
    assert(power_ec_read(1) == -10 && !lock);
    presence = 2;
    bank = 0xff; /* A selector read would previously abort with -11. */
    event_bits = 0x20;
    assert(power_ec_read(1) == -6 && !lock && !write_command);
    event_bits = 0;
    assert(power_ec_read(1) == 2 && !lock && writes == 1 && bank == 1);
    assert(power_ec_read(12) == 11400 && requested == 0x15);
    assert(power_ec_read(15) == 2 && requested == 6);
    assert(power_ec_read(14) == 5000 && requested == 0x1f);
    assert(bank == 1);
    assert(power_ec_read(1) == 2 && !lock && writes == 2);
    bank = 0;
    // A 2 GHz TSC advances by 10,000 clocks per simulated poll. Each
    // handoff takes 1.5 ms, longer than the entire old selector budget.
    delay_polls = 300;
    clock_ticks = 0;
    assert(power_ec_read(1) == 2 && !lock && writes == 3 && bank == 1);
    assert(clock_ticks >= 9000000 && !busy_polls);
    assert(power_ec_read(12) == 11400 && !lock);
    // Calibration changes the budget. At 3 GHz a 24M-cycle wait
    // should still complete within the 10 ms write handshake.
    ticks_per_ms = 3000000;
    delay_polls = 2400;
    clock_ticks = 0;
    assert(power_ec_read(1) == 2 && !lock && writes == 4);
    ticks_per_ms = 2000000;
    delay_polls = 0;
    for (pause_write = 3; pause_write <= 5; ++pause_write) {
        state = clock_ticks = 0;
        int count = writes;
        assert(power_ec_read(1) == -4-pause_write && !lock);
        assert(writes == count + (pause_write == 5));
        assert(power_ec_status() == 2);
        int bound = pause_write == 5 ? 40000000 : 20000000;
        assert(clock_ticks >= bound && clock_ticks < bound+200000);
    }
    puts("Dell EC transaction tests passed");
    return 0;
}
