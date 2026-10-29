# The maintenance workload: a mixed stream of restarts, collections, snapshot checks and transactions
# run against a reference model through each library's maintenance table.
flash_durability_add_module(maintenance
    SOURCES src/checks.c src/executor.c src/measure.c src/models.c src/recovery.c src/record.c
            src/run.c src/sample.c src/transaction.c
    DEPENDS choice flashsim jsonl kvapi oracle refmodel scan workload
)
