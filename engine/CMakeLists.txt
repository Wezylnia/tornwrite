# The flashkv storage engine. It depends on no other module of the project; its public headers are in
# include/flashkv and its internal units in src.
flash_durability_add_module(flashkv
    SOURCES src/anchor.c src/anchor_log.c src/crc32c.c src/codec.c src/entries.c src/format.c
            src/iterator.c
            src/recovery.c
            src/sector_allocation.c src/sector_table.c src/series.c src/series_format.c src/series_time.c
            src/snapshot.c src/store.c
            src/store_lock.c src/store_log.c
            src/worst_case_cost.c
)
