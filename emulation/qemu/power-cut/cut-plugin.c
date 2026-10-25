/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A QEMU TCG plugin that cuts a run at an instruction. The count is the number of instructions that
 * the emulated machine has executed, so under -icount a run stops at the same instruction every
 * time. With cut=<count> the process exits with status 42 when that instruction is reached, and the
 * host files that the guest wrote before are left as they are. Without cut the plugin only counts,
 * and it prints "instructions=<count>" to standard error when QEMU exits. The plugin is built
 * against qemu-plugin.h, which is GPL-2.0-or-later, so the plugin carries the same licence. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <qemu-plugin.h>
#include <unistd.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

static uint64_t executed;
static uint64_t cut_at;

static void count_instruction(unsigned int vcpu_index, void *userdata)
{
    (void)vcpu_index;
    (void)userdata;
    executed += 1U;
    if (cut_at != 0U && executed == cut_at) {
        _exit(42);
    }
}

static void translate_block(qemu_plugin_id_t id, struct qemu_plugin_tb *block)
{
    size_t count = qemu_plugin_tb_n_insns(block);

    (void)id;
    for (size_t index = 0U; index < count; index++) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(block, index);

        qemu_plugin_register_vcpu_insn_exec_cb(insn, count_instruction, QEMU_PLUGIN_CB_NO_REGS,
                                               NULL);
    }
}

static void report_count(qemu_plugin_id_t id, void *userdata)
{
    (void)id;
    (void)userdata;
    (void)fprintf(stderr, "instructions=%llu\n", (unsigned long long)executed);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc,
                                           char **argv)
{
    (void)info;
    cut_at = 0U;
    for (int index = 0; index < argc; index++) {
        if (strncmp(argv[index], "cut=", 4) == 0) {
            cut_at = strtoull(argv[index] + 4, NULL, 10);
        }
    }
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate_block);
    qemu_plugin_register_atexit_cb(id, report_count, NULL);
    return 0;
}
