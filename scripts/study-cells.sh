#!/usr/bin/env bash
# Defines the cells of the graded study: the main geometry, the campaign seed, the
# workload families, the cut kinds, the model cells and their bounds. The graded run, the recall run
# and the region-growth run source this file, so the cells are defined once. It is sourced, not run.

STUDY_MAIN_GEOMETRY=16x4096-prog1
STUDY_CAMPAIGN_SEED=0x20261018
STUDY_SEEDS=(0x20261018 0x20261019 0x20261020)
STUDY_STORES=(littlefs spiffs zephyr_nvs esp_idf_nvs levelx flashdb zephyr_settings easyflash flashkv zms)
STUDY_MIXED_BYTES=1
STUDY_ERASE_DEVIATIONS=1
STUDY_ERASE_DEVIATIONS_LARGER=2
# The run limit of the second erase bound. That bound runs once, at this limit, with no rerun.
STUDY_ERASE_LARGER_RUN_LIMIT=100000
# The seed on which flashdb's erase cells run the second erase bound. On the other seeds they stop
# at the first bound.
STUDY_FLASHDB_SECOND_BOUND_SEED=0x20261019

# The workload families. Each family is a set of the five flags of the verdict analysis: retry,
# preload, units, resident keys and collection. Its words are given in the order run_exploration takes
# them; an empty word list is the base update.
STUDY_FAMILY_NAMES=(
    base
    retry
    units
    retry-units
    preload
    preload-retry
    preload-units
    preload-retry-units
    preload-resident-keys
    preload-collection
)
STUDY_FAMILY_WORDS=(
    ""
    "retry"
    "units"
    "retry units"
    "preload"
    "preload retry"
    "preload units"
    "preload retry units"
    "preload resident-keys"
    "preload collection"
)

# The model cells, from the most benign to the most hostile. A cell has a value-change
# bound and a flag that tells whether the program settles the unstable bits it reaches.
STUDY_CELL_NAMES=(
    torn-stable-vc0
    unstable-read-vc1
    unstable-read-vc2
    unsettled-program-vc1
    unsettled-program-vc2
)
STUDY_CELL_VALUE_CHANGES=(0 1 2 1 2)
STUDY_CELL_SETTLES=(1 1 1 0 0)

# The cut kinds: the program operations of the update, or its erase operations (the word erase).
STUDY_CUT_KINDS=(program erase)

# study_build_exploration_args <family index> <cut kind> <cell index> <erase deviation bound>
# Fills the array STUDY_EXPLORATION_ARGS with the switch words that follow the pruning argument of
# run_exploration. The value-change bound and the run limit are passed by the caller.
study_build_exploration_args() {
    local family="$1" cut="$2" cell="$3" erase_bound="$4" word
    STUDY_EXPLORATION_ARGS=()
    for word in ${STUDY_FAMILY_WORDS[$family]}; do
        STUDY_EXPLORATION_ARGS+=("$word")
    done
    if [ "$cut" = erase ]; then
        STUDY_EXPLORATION_ARGS+=(erase)
    fi
    if [ "${STUDY_CELL_SETTLES[$cell]}" = 1 ]; then
        STUDY_EXPLORATION_ARGS+=(settle)
    fi
    STUDY_EXPLORATION_ARGS+=(mixed-bytes "$STUDY_MIXED_BYTES" erase-deviations "$erase_bound")
}

# study_second_erase_bound_applies <library> <seed>
# Succeeds when an erase cell of the library and seed runs the second erase bound. Every store runs it, except
# flashdb, which runs it on STUDY_FLASHDB_SECOND_BOUND_SEED only.
study_second_erase_bound_applies() {
    if [ "$1" = flashdb ]; then
        [ "$2" = "$STUDY_FLASHDB_SECOND_BOUND_SEED" ]
        return
    fi
    return 0
}

# study_store_word_is_valid <stores>
# Succeeds when the word is study store names separated by single commas, each one of STUDY_STORES.
study_store_word_is_valid() {
    local name
    [[ "$1" =~ ^[a-z_]+(,[a-z_]+)*$ ]] || return 1
    for name in ${1//,/ }; do
        case " ${STUDY_STORES[*]} " in
            *" ${name} "*) ;;
            *) return 1 ;;
        esac
    done
}

# study_cut_applies <family index> <cut kind>
# Succeeds when the cut kind reaches operations of the update in the family. An erase cut needs the
# preload, because the base update of every store has no erase operation.
study_cut_applies() {
    if [ "$2" = program ]; then
        return 0
    fi
    case " ${STUDY_FAMILY_WORDS[$1]} " in
        *" preload "*) return 0 ;;
    esac
    return 1
}

# study_tool_completed <exit status> <summary>
# Succeeds when run_exploration ran to its summary. It exits with status 1 after writing the summary
# when some run violated an oracle rule; that is a result. Any other status is a failure.
study_tool_completed() {
    if [ "$1" -eq 0 ]; then
        return 0
    fi
    if [ "$1" -eq 1 ]; then
        case "$2" in
            records=*) return 0 ;;
        esac
    fi
    return 1
}

# study_violating_runs <summary>
# Prints the violating run count of run_exploration's summary, or nothing when the summary has no such field.
study_violating_runs() {
    printf '%s\n' "$1" | sed -n 's/.*violating_runs=\([0-9][0-9]*\).*/\1/p' | head -n 1
}

# study_needs_larger_limit <attempt> <summary> <records file>
# Succeeds when the first attempt of a cell stopped at the run limit with no violating run, so the cell runs
# once more at ten times the limit. A cell with a violating run already has its verdict, and a larger limit
# can only add violations, so its records are kept as they are.
study_needs_larger_limit() {
    [ "$1" -eq 1 ] && [ -f "$3" ] && study_record_is_incomplete "$3" &&
        [ "$(study_violating_runs "$2")" = 0 ]
}

# study_record_is_incomplete <records file>
# Succeeds when some record of the file ends at the run limit, so the file lacks cases of the walk.
study_record_is_incomplete() {
    grep -q '"complete":false' "$1"
}
