#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <trace-cmd/trace-cmd.h>

enum { CPU_COUNT = 4, RECORD_LIMIT = 256 };

static void check_record(struct tep_record *actual, const struct tep_record *expected,
                         int cpu, unsigned long long requested)
{
    if (!actual || actual->offset != expected->offset || actual->cpu != cpu ||
        actual->ts != expected->ts || actual->missed_events != expected->missed_events ||
        actual->record_size != expected->record_size || actual->size != expected->size ||
        memcmp(actual->data, expected->data, expected->size) != 0) {
        fprintf(stderr, "CPU %d: lookup at %llu differs from sequential record at %llu\n",
                cpu, requested, expected->offset);
        assert(0);
    }
    tracecmd_free_record(actual);
}

static void check_at(struct tracecmd_input *input, const struct tep_record *expected,
                     int cpu, unsigned long long offset)
{
    int actual_cpu = -1;
    struct tep_record *actual = tracecmd_read_at(input, offset, &actual_cpu);
    assert(actual_cpu == cpu);
    check_record(actual, expected, cpu, offset);
}

int main(int argc, char **argv)
{
    struct tep_record *records[CPU_COUNT][RECORD_LIMIT];
    int length = 0;

    assert(argc == 2);
    struct tracecmd_input *reference = tracecmd_open(argv[1], TRACECMD_FL_LOAD_NO_PLUGINS);
    struct tracecmd_input *input = tracecmd_open(argv[1], TRACECMD_FL_LOAD_NO_PLUGINS);
    assert(reference && input);
    assert(tep_get_cpus(tracecmd_get_tep(reference)) == CPU_COUNT);

    for (int cpu = 0; cpu < CPU_COUNT; ++cpu) {
        int count = 0;
        struct tep_record *entry = tracecmd_read_cpu_first(reference, cpu);
        while (entry) {
            assert(count < RECORD_LIMIT);
            records[cpu][count++] = entry;
            entry = tracecmd_read_data(reference, cpu);
        }
        assert(count > 100 && (!length || count == length));
        length = count;
    }

    for (int row = 0; row < length; ++row)
        for (int cpu = 0; cpu < CPU_COUNT; ++cpu)
            check_at(input, records[cpu][row], cpu, records[cpu][row]->offset);

    for (int row = length - 1; row >= 0; --row)
        for (int cpu = CPU_COUNT - 1; cpu >= 0; --cpu) {
            const struct tep_record *entry = records[cpu][row];
            check_at(input, entry, cpu, entry->offset + entry->record_size - 1);
        }

    for (int row = 0; row + 1 < length; row += 3)
        for (int cpu = 0; cpu < CPU_COUNT; ++cpu) {
            const struct tep_record *entry = records[cpu][row];
            const struct tep_record *next = records[cpu][row + 1];
            check_at(input, entry, cpu, entry->offset);
            check_at(input, entry, cpu, entry->offset);
            check_record(tracecmd_read_data(input, cpu), next, cpu, next->offset);
        }

    for (int cpu = 0; cpu < CPU_COUNT; ++cpu)
        for (int row = 0; row < length; ++row)
            tracecmd_free_record(records[cpu][row]);
    tracecmd_close(input);
    tracecmd_close(reference);
    return 0;
}
