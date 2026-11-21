# Unit and bounded-scan tests. The directory tree mirrors the source tree.
flash_durability_add_test(input_generator.core SOURCE input_generator/test_input_generator.c)
target_include_directories(test_input_generator PRIVATE ${PROJECT_SOURCE_DIR}/tests)
# The bit-flip tool is a test tool that other tests link. It is not a fault model.
add_library(flash_image_bit_flip STATIC flash_image/flash_image_bit_flip.c)
target_include_directories(flash_image_bit_flip PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/flash_image)
target_link_libraries(flash_image_bit_flip PUBLIC flashsim)
flash_durability_enable_warnings(flash_image_bit_flip)
flash_durability_add_test(flash_image.bit_flip
    SOURCE flash_image/test_bit_flip.c LIBRARIES flash_image_bit_flip flashsim)
flash_durability_add_test(jsonl.record SOURCE harness/jsonl/test_jsonl_record.c LIBRARIES jsonl)
target_include_directories(test_jsonl_record PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(choice.core SOURCE harness/choice/test_choice.c LIBRARIES choice)
target_include_directories(test_choice PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(choice.by_bound
    SOURCE harness/choice/test_choice_by_bound.c LIBRARIES choice)
target_include_directories(test_choice_by_bound PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(choice.answer_for_bound
    SOURCE harness/choice/test_choice_answer_for_bound.c LIBRARIES choice)
target_include_directories(test_choice_answer_for_bound PRIVATE ${PROJECT_SOURCE_DIR}/tests)

flash_durability_add_test(flashsim.core
    SOURCE harness/flashsim/test_flashsim_core.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.clean_cut
    SOURCE harness/flashsim/test_clean_cut.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.torn_ops
    SOURCE harness/flashsim/test_torn_ops.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.program_capture
    SOURCE harness/flashsim/test_program_capture.c LIBRARIES flashsim choice)
flash_durability_add_test(flashsim.device_state
    SOURCE harness/flashsim/test_device_state.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.pre_program_erase
    SOURCE harness/flashsim/test_pre_program_erase.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.image
    SOURCE harness/flashsim/test_flash_image.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.access_limits
    SOURCE harness/flashsim/test_access_limits.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.nor_generated
    SOURCE harness/flashsim/test_nor_generated.c LIBRARIES flashsim)
target_include_directories(test_nor_generated PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(flashsim.trace
    SOURCE harness/flashsim/test_flash_trace.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.trace_replay
    SOURCE harness/flashsim/test_trace_replay.c LIBRARIES flashsim)
target_include_directories(test_trace_replay PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(flashsim.first_access_resolution
    SOURCE harness/flashsim/test_first_access_resolution.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.byte_state
    SOURCE harness/flashsim/test_byte_state.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.settled_bytes
    SOURCE harness/flashsim/test_settled_bytes.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.settling_program
    SOURCE harness/flashsim/test_settling_program.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.mixed_byte
    SOURCE harness/flashsim/test_mixed_byte.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.erase_resolution
    SOURCE harness/flashsim/test_erase_resolution.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.held_reads
    SOURCE harness/flashsim/test_held_reads.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.range_reads
    SOURCE harness/flashsim/test_range_reads.c LIBRARIES flashsim choice)
target_link_options(test_range_reads PRIVATE -Wl,--wrap=malloc)
flash_durability_add_test(double_read.checker
    SOURCE harness/double_read/test_double_read.c LIBRARIES double_read choice)
target_include_directories(test_double_read PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(double_read.record
    SOURCE harness/double_read/test_double_read_record.c LIBRARIES double_read)
flash_durability_add_test(call_stack.capture
    SOURCE harness/call_stack/test_call_stack.c LIBRARIES call_stack)
flash_durability_add_test(double_read_scan.run
    SOURCE harness/double_read_scan/test_double_read_scan.c
    LIBRARIES double_read_scan littlefs_scan_target)
flash_durability_add_test(double_read_scan.campaign
    SOURCE harness/double_read_scan/test_double_read_campaign.c
    LIBRARIES double_read_scan littlefs_scan_target)
add_executable(call_stack_probe harness/call_stack/call_stack_probe.c)
target_link_libraries(call_stack_probe PRIVATE call_stack)
flash_durability_enable_warnings(call_stack_probe)
flash_durability_add_test(flashsim.end_of_life
    SOURCE harness/flashsim/test_end_of_life.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.end_of_life_interactions
    SOURCE harness/flashsim/test_end_of_life_interactions.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.end_of_life_generated
    SOURCE harness/flashsim/test_end_of_life_generated.c LIBRARIES flashsim)
target_include_directories(test_end_of_life_generated PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(flashsim.board_profiles
    SOURCE harness/flashsim/test_board_profiles.c LIBRARIES flashsim)
flash_durability_add_test(flashsim.stm32_boards
    SOURCE harness/flashsim/test_stm32_boards.c LIBRARIES flashsim)

flash_durability_add_test(refmodel.core
    SOURCE harness/refmodel/test_refmodel.c LIBRARIES refmodel)
target_include_directories(test_refmodel PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(workload.core
    SOURCE harness/workload/test_workload.c LIBRARIES workload)
target_include_directories(test_workload PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(workload.mixed
    SOURCE harness/workload/test_mixed_workload.c LIBRARIES workload)
target_include_directories(test_mixed_workload PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(comparison.cut_position
    SOURCE harness/comparison/test_cut_position.c LIBRARIES comparison)
target_include_directories(test_cut_position PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(comparison.statistics
    SOURCE harness/comparison/test_statistics.c LIBRARIES comparison)
target_include_directories(test_statistics PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(comparison.measured_run
    SOURCE harness/comparison/test_measured_run.c LIBRARIES comparison flashkv_scan_target)
target_include_directories(test_measured_run PRIVATE ${PROJECT_SOURCE_DIR}/tests
    ${PROJECT_SOURCE_DIR}/harness/comparison/src)
flash_durability_add_test(comparison.endurance_model
    SOURCE harness/comparison/test_endurance_model.c LIBRARIES comparison)
target_include_directories(test_endurance_model PRIVATE
    ${PROJECT_SOURCE_DIR}/harness/comparison/src)
flash_durability_add_test(comparison.endurance
    SOURCE harness/comparison/test_endurance.c LIBRARIES comparison flashkv_scan_target flashsim)
flash_durability_add_test(comparison.endurance_record
    SOURCE harness/comparison/test_endurance_record.c LIBRARIES comparison)
flash_durability_add_test(comparison.cut_recovery
    SOURCE harness/comparison/test_cut_recovery.c LIBRARIES comparison flashkv_scan_target)
target_include_directories(test_cut_recovery PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(comparison.recovery_progress
    SOURCE harness/comparison/test_recovery_progress.c LIBRARIES comparison flashkv_scan_target)
flash_durability_add_test(comparison.progress_oracle
    SOURCE harness/comparison/test_progress_oracle.c LIBRARIES comparison littlefs_scan_target)
target_include_directories(test_progress_oracle PRIVATE
    ${PROJECT_SOURCE_DIR}/harness/comparison/src)
flash_durability_add_test(comparison.operation_observer
    SOURCE harness/comparison/test_operation_observer.c LIBRARIES comparison flashkv_scan_target)
flash_durability_add_test(comparison.comparison_record
    SOURCE harness/comparison/test_comparison_record.c LIBRARIES comparison)
target_include_directories(test_comparison_record PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(comparison.capacity
    SOURCE harness/comparison/test_capacity.c LIBRARIES comparison flashkv_scan_target)
target_include_directories(test_capacity PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(comparison.flashkv_bound
    SOURCE harness/comparison/test_flashkv_bound.c LIBRARIES comparison flashkv_kv flashsim)
target_include_directories(test_flashkv_bound PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(comparison.report
    SOURCE harness/comparison/test_comparison_report.c LIBRARIES comparison flashkv_kv flashkv_scan_target)
target_include_directories(test_comparison_report PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(oracle.rules
    SOURCE harness/oracle/test_oracle.c LIBRARIES oracle refmodel)
target_include_directories(test_oracle PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(oracle.observation
    SOURCE harness/oracle/test_oracle_observation.c LIBRARIES oracle refmodel)
flash_durability_add_test(scan.record SOURCE harness/scan/test_scan_record.c LIBRARIES scan)
target_include_directories(test_scan_record PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(scan.stream_checks SOURCE harness/scan/test_stream_checks.c)
flash_durability_add_test(scan.littlefs SOURCE harness/scan/test_scan.c LIBRARIES scan littlefs_scan_target)
flash_durability_add_test(scan.cold_restart
    SOURCE harness/scan/test_scan_cold_restart.c LIBRARIES scan littlefs_scan_target)
target_include_directories(test_scan_cold_restart PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(scan.arming
    SOURCE harness/scan/test_scan_arming.c LIBRARIES scan littlefs_scan_target)
target_include_directories(test_scan_arming PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(scan.held_reads
    SOURCE harness/scan/test_scan_held_reads.c LIBRARIES scan littlefs_scan_target)
target_include_directories(test_scan_held_reads PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(scan.replay
    SOURCE harness/scan/test_scan_replay.c LIBRARIES scan littlefs_scan_target)
flash_durability_add_test(scan.deferred_case
    SOURCE harness/scan/test_deferred_case.c LIBRARIES scan littlefs_scan_target)
target_include_directories(test_deferred_case PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(scan.nested_sweep
    SOURCE harness/scan/test_nested_sweep.c LIBRARIES scan flashdb_scan_target choice)
target_include_directories(test_nested_sweep PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
# The equivalence check runs for tens of minutes, so it is built on request and is not a CTest entry.
add_executable(test_nested_sweep_snapshot_equivalence EXCLUDE_FROM_ALL
    harness/scan/test_nested_sweep_snapshot_equivalence.c)
target_link_libraries(test_nested_sweep_snapshot_equivalence PRIVATE scan flashdb_scan_target choice unity)
target_include_directories(test_nested_sweep_snapshot_equivalence PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_enable_warnings(test_nested_sweep_snapshot_equivalence)
flash_durability_add_test(scan.deferred_erase_case
    SOURCE harness/scan/test_deferred_erase_case.c LIBRARIES scan littlefs_scan_target)
flash_durability_add_test(scan.deferred_case_settling
    SOURCE harness/scan/test_deferred_case_settling.c
    LIBRARIES scan littlefs_scan_target flashdb_scan_target)
flash_durability_add_test(scan.degradation_case
    SOURCE harness/scan/test_degradation_case.c LIBRARIES scan littlefs_scan_target)
flash_durability_add_test(scan.degradation_case_rules
    SOURCE harness/scan/test_degradation_case_rules.c
    LIBRARIES scan choice esp_idf_nvs_scan_target flashdb_scan_target zms_scan_target
              zephyr_nvs_scan_target)
flash_durability_add_test(scan.degradation_record
    SOURCE harness/scan/test_degradation_record.c LIBRARIES scan)
flash_durability_add_test(scan.degradation_campaign
    SOURCE harness/scan/test_degradation_campaign.c LIBRARIES scan littlefs_scan_target)
flash_durability_add_test(scan.deferred_case_watch
    SOURCE harness/scan/test_deferred_case_watch.c LIBRARIES scan littlefs_scan_target)
flash_durability_add_test(scan.deferred_cut
    SOURCE harness/scan/test_deferred_cut.c LIBRARIES scan littlefs_scan_target)
flash_durability_add_test(scan.preload
    SOURCE harness/scan/test_scan_preload.c LIBRARIES scan littlefs_scan_target flashkv_scan_target
    zms_scan_target zephyr_nvs_scan_target)
target_include_directories(test_scan_preload PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(scan.uncut
    SOURCE harness/scan/test_scan_uncut.c LIBRARIES scan littlefs_scan_target)
target_include_directories(test_scan_uncut PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
flash_durability_add_test(scan.uncut_plans
    SOURCE harness/scan/test_scan_uncut_plans.c LIBRARIES scan zephyr_nvs_scan_target)
target_include_directories(test_scan_uncut_plans PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
flash_durability_add_test(scan.campaign_end
    SOURCE harness/scan/test_campaign_end_record.c LIBRARIES scan)
target_include_directories(test_campaign_end_record PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
flash_durability_add_test(scan.programmed_erases
    SOURCE harness/scan/test_scan_programmed_erases.c LIBRARIES scan littlefs_scan_target
    flashkv_scan_target zms_scan_target esp_idf_nvs_scan_target flashdb_scan_target
    spiffs_scan_target zephyr_nvs_scan_target)
target_include_directories(test_scan_programmed_erases PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(scan.residency SOURCE harness/scan/test_residency.c LIBRARIES scan)
target_include_directories(test_residency PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(scan.sample
    SOURCE harness/scan/test_scan_sample.c LIBRARIES scan littlefs_scan_target flashdb_scan_target)
target_include_directories(test_scan_sample PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(scan.workload_sample
    SOURCE harness/scan/test_workload_sample.c LIBRARIES scan flashkv_scan_target)
flash_durability_add_test(explore.sequence
    SOURCE harness/explore/test_explore_sequence.c LIBRARIES explore)
target_include_directories(test_explore_sequence PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(explore.state_set
    SOURCE harness/explore/test_explore_state_set.c LIBRARIES explore)
target_include_directories(test_explore_state_set PRIVATE ${PROJECT_SOURCE_DIR}/harness/explore/src)
target_include_directories(test_explore_state_set PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(explore.first_values_in_state_key
    SOURCE harness/explore/test_first_values_in_state_key.c
    LIBRARIES explore littlefs_scan_target scan choice workload kvapi)
target_include_directories(test_first_values_in_state_key PRIVATE ${PROJECT_SOURCE_DIR}/harness/explore/src)
flash_durability_add_test(explore.case
    SOURCE harness/explore/test_explore_case.c LIBRARIES explore flashdb_scan_target littlefs_scan_target zephyr_nvs_scan_target)
flash_durability_add_test(explore.watch
    SOURCE harness/explore/test_explore_watch.c LIBRARIES explore flashdb_scan_target littlefs_scan_target)
flash_durability_add_test(explore.record
    SOURCE harness/explore/test_explore_record.c LIBRARIES explore)
flash_durability_add_test(explore.result_line
    SOURCE harness/explore/test_explore_result_line.c LIBRARIES explore)
flash_durability_add_test(explore.campaign
    SOURCE harness/explore/test_explore_campaign.c LIBRARIES explore littlefs_scan_target)
target_include_directories(test_explore_campaign PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
flash_durability_add_test(explore.progress
    SOURCE harness/explore/test_explore_progress.c LIBRARIES explore littlefs_scan_target)
target_include_directories(test_explore_progress PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
flash_durability_add_test(explore.status
    SOURCE harness/explore/test_explore_status.c LIBRARIES explore littlefs_scan_target)
target_include_directories(test_explore_status PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
flash_durability_add_test(explore.erase_case
    SOURCE harness/explore/test_explore_erase_case.c LIBRARIES explore littlefs_scan_target)
flash_durability_add_test(explore.resolution_against_eager_draws
    SOURCE harness/explore/test_resolution_against_eager_draws.c LIBRARIES explore scan choice)
flash_durability_add_test(explore.walk_against_per_bit_draw_at_flashdb_cut
    SOURCE harness/explore/test_walk_against_per_bit_draw_at_flashdb_cut.c
    LIBRARIES explore scan choice flashdb_scan_target)
flash_durability_add_test(explore.model_boundaries
    SOURCE harness/explore/test_explore_model_boundaries.c LIBRARIES explore)
flash_durability_add_test(explore.boundary_store_records
    SOURCE harness/explore/test_boundary_store_records.c LIBRARIES explore scan)
target_compile_definitions(test_boundary_store_records PRIVATE
    BOUNDARY_FIXTURE_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/scripts/analysis/fixtures/boundary-stores"
    BOUNDARY_ACTUAL_DIRECTORY="${CMAKE_CURRENT_BINARY_DIR}")

flash_durability_add_test(scan_cli.arguments
    SOURCE tools/scan_cli/test_arguments.c LIBRARIES scan_cli)
target_include_directories(test_arguments PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(scan_cli.weights
    SOURCE tools/scan_cli/test_weights.c LIBRARIES scan_cli)
flash_durability_add_test(scan_cli.replay_request
    SOURCE tools/scan_cli/test_replay_request.c LIBRARIES scan_cli)
flash_durability_add_test(scan_cli.exploration_request
    SOURCE tools/scan_cli/test_exploration_request.c LIBRARIES scan_cli)
flash_durability_add_test(scan_cli.plan_word
    SOURCE tools/scan_cli/test_plan_word.c LIBRARIES scan_cli)
flash_durability_add_test(scan_cli.progress_word
    SOURCE tools/scan_cli/test_progress_word.c LIBRARIES scan_cli)
flash_durability_add_test(scan_cli.plan_request
    SOURCE tools/scan_cli/test_plan_request.c LIBRARIES scan_cli)
flash_durability_add_test(scan_cli.trace
    SOURCE tools/scan_cli/test_trace.c LIBRARIES scan_cli flashsim choice)
target_include_directories(test_trace PRIVATE ${PROJECT_SOURCE_DIR}/tests)

flash_durability_add_test(tools.comparison_libraries
    SOURCE tools/comparison_libraries/test_comparison_libraries.c LIBRARIES comparison_libraries)

flash_durability_add_test(shrink.core
    SOURCE harness/shrink/test_shrink.c LIBRARIES shrink)
target_include_directories(test_shrink PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(shrink.scan_case
    SOURCE harness/shrink/test_shrink_scan_case.c LIBRARIES shrink flashdb_scan_target)

flash_durability_add_test(adapters.adapter_workload
    SOURCE adapters/test_adapter_workload.c
    LIBRARIES kvapi workload refmodel oracle flashsim)
target_include_directories(test_adapter_workload PRIVATE ${PROJECT_SOURCE_DIR}/tests/adapters)

flash_durability_add_test(littlefs.kv
    SOURCE adapters/littlefs/test_littlefs_kv.c
    LIBRARIES littlefs_kv littlefs_scan_target workload refmodel oracle flashsim)
target_include_directories(test_littlefs_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests/adapters)
flash_durability_add_test(littlefs.cross_pair
    SOURCE adapters/littlefs/test_littlefs_cross_pair.c
    LIBRARIES littlefs_kv littlefs_scan_target flashsim)
flash_durability_add_test(littlefs.cross_pair_scan
    SOURCE adapters/littlefs/test_littlefs_cross_pair_scan.c
    LIBRARIES scan littlefs_scan_target)
target_include_directories(test_littlefs_cross_pair_scan PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
flash_durability_add_test(littlefs.collect
    SOURCE adapters/littlefs/test_littlefs_collect.c
    LIBRARIES littlefs_kv flashsim choice)
flash_durability_add_test(littlefs.refused_read
    SOURCE adapters/littlefs/test_littlefs_refused_read.c
    LIBRARIES littlefs_kv flashsim choice)
target_include_directories(test_littlefs_refused_read PRIVATE ${PROJECT_SOURCE_DIR}/adapters/littlefs/src)
flash_durability_add_test(littlefs.worn_blocks
    SOURCE adapters/littlefs/test_littlefs_worn_blocks.c
    LIBRARIES littlefs_kv flashsim choice)
flash_durability_add_test(spiffs.collect
    SOURCE adapters/spiffs/test_spiffs_collect.c
    LIBRARIES spiffs_kv flashsim choice)
flash_durability_add_test(spiffs.refused_read
    SOURCE adapters/spiffs/test_spiffs_refused_read.c
    LIBRARIES spiffs_kv flashsim choice)
target_include_directories(test_spiffs_refused_read PRIVATE ${PROJECT_SOURCE_DIR}/adapters/spiffs/src)
flash_durability_add_test(zms.refused_read
    SOURCE adapters/zms/test_zms_refused_read.c
    LIBRARIES zms_kv flashsim choice)
flash_durability_add_test(zms.collect
    SOURCE adapters/zms/test_zms_collect.c
    LIBRARIES zms_kv flashsim choice)
flash_durability_add_test_parts(flashdb.kv PARTS 4
    SOURCE adapters/flashdb/test_flashdb_kv.c
    LIBRARIES flashdb_kv workload refmodel oracle flashsim)
target_include_directories(test_flashdb_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests/adapters)
# The four-byte program unit build of the adapter: these tests exist only in that build tree.
if(FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS EQUAL 32)
    flash_durability_add_test(flashdb.word_units
        SOURCE adapters/flashdb/test_flashdb_word_units.c LIBRARIES flashdb_kv workload refmodel oracle flashsim)
    target_include_directories(test_flashdb_word_units PRIVATE ${PROJECT_SOURCE_DIR}/tests/adapters)
    target_include_directories(test_flashdb_word_units PRIVATE ${PROJECT_SOURCE_DIR}/tests)
endif()
flash_durability_add_test(flashdb.refused_read
    SOURCE adapters/flashdb/test_flashdb_refused_read.c
    LIBRARIES flashdb_kv flashsim choice)
target_include_directories(test_flashdb_refused_read PRIVATE ${PROJECT_SOURCE_DIR}/adapters/flashdb/src)
flash_durability_add_test(flashdb.scan
    SOURCE adapters/flashdb/test_flashdb_scan.c
    LIBRARIES flashdb_scan_target)
target_include_directories(test_flashdb_scan PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
target_include_directories(test_flashdb_scan PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test_parts(flashdb.exploration PARTS 2
    SOURCE adapters/flashdb/test_flashdb_exploration.c
    LIBRARIES explore choice flashdb_scan_target)
flash_durability_add_test(easyflash.kv
    SOURCE adapters/easyflash/test_easyflash_kv.c
    LIBRARIES easyflash_kv workload refmodel oracle flashsim choice kvapi)
target_include_directories(test_easyflash_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests/adapters
    ${PROJECT_SOURCE_DIR}/tests)
# The library's state is zeroed at each create, so every variable of the library must be in the zeroed
# section, and no named symbol of the library may be in .data.
add_test(NAME easyflash.state_sections
    COMMAND bash ${PROJECT_SOURCE_DIR}/scripts/check-easyflash-state.sh $<TARGET_FILE:easyflash_vendor>)
flash_durability_set_test_directory(easyflash.state_sections)
flash_durability_add_test(easyflash.refused_read
    SOURCE adapters/easyflash/test_easyflash_refused_read.c
    LIBRARIES easyflash_kv flashsim choice kvapi)
flash_durability_add_test(easyflash.scan
    SOURCE adapters/easyflash/test_easyflash_scan.c
    LIBRARIES easyflash_scan_target scan flashsim kvapi)
flash_durability_add_test(easyflash.preload
    SOURCE adapters/easyflash/test_easyflash_preload.c
    LIBRARIES easyflash_scan_target scan flashsim kvapi)
target_include_directories(test_easyflash_preload PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(regressions.easyflash.preloaded_program_cut
    SOURCE regressions/easyflash/test_easyflash_preloaded_program_cut.c
    LIBRARIES easyflash_scan_target explore scan choice)
flash_durability_add_test(regressions.flashdb.recorded_cuts
    SOURCE regressions/flashdb/test_flashdb_recorded_cuts.c
    LIBRARIES scan flashdb_scan_target)
flash_durability_add_test(regressions.flashdb.recovery_draws
    SOURCE regressions/flashdb/test_flashdb_recovery_draws.c
    LIBRARIES flashdb_kv workload choice flashsim)
flash_durability_add_test(regressions.flashdb.recovery_status_reads
    SOURCE regressions/flashdb/test_flashdb_recovery_status_reads.c
    LIBRARIES scan flashdb_scan_target flashdb_kv workload choice flashsim)
flash_durability_add_test(regressions.flashdb.failed_move_chunk_loses_record
    SOURCE regressions/flashdb/test_flashdb_failed_move_chunk_loses_record.c
    LIBRARIES flashdb_kv choice flashsim)
flash_durability_add_test(regressions.flashdb.preloaded_probe_unwritable
    SOURCE regressions/flashdb/test_flashdb_preloaded_probe_unwritable.c
    LIBRARIES scan flashdb_scan_target choice)
flash_durability_add_test(regressions.flashdb.preloaded_torn_header_erased
    SOURCE regressions/flashdb/test_flashdb_preloaded_torn_header_erased.c
    LIBRARIES scan flashdb_scan_target choice)
flash_durability_add_test(regressions.flashdb.collection_cut_partial_value
    SOURCE regressions/flashdb/test_flashdb_collection_cut_partial_value.c
    LIBRARIES maintenance flashdb_scan_target choice)
flash_durability_add_test(regressions.flashkv.recorded_cuts
    SOURCE regressions/flashkv/test_flashkv_recorded_cuts.c
    LIBRARIES scan flashkv_scan_target choice)
flash_durability_add_test(regressions.flashkv.full_store_probe_refusal
    SOURCE regressions/flashkv/test_full_store_probe_refusal.c
    LIBRARIES maintenance flashkv_scan_target flashkv_kv flashsim choice)
flash_durability_add_test(regressions.flashkv.series_torn_first_record
    SOURCE regressions/flashkv/test_flashkv_series_torn_first_record.c
    LIBRARIES flashkv flashkv_kv flashsim choice)
flash_durability_add_test(regressions.flashkv.series_flipped_header
    SOURCE regressions/flashkv/test_flashkv_series_flipped_header.c
    LIBRARIES flashkv flashkv_kv flashsim choice)
flash_durability_add_test(regressions.zms.recorded_cuts
    SOURCE regressions/zms/test_zms_recorded_cuts.c
    LIBRARIES scan zms_scan_target)
flash_durability_add_test(regressions.zephyr_nvs.recorded_cuts
    SOURCE regressions/zephyr_nvs/test_zephyr_nvs_recorded_cuts.c
    LIBRARIES scan zephyr_nvs_scan_target zephyr_nvs_kv workload choice flashsim)
flash_durability_add_test(regressions.zephyr_nvs.partly_programmed_entry
    SOURCE regressions/zephyr_nvs/test_zephyr_nvs_partly_programmed_entry.c
    LIBRARIES scan zephyr_nvs_scan_target choice)
flash_durability_add_test(regressions.zephyr_nvs.preloaded_torn_erase
    SOURCE regressions/zephyr_nvs/test_zephyr_nvs_preloaded_torn_erase.c
    LIBRARIES scan zephyr_nvs_scan_target choice)
target_include_directories(test_zephyr_nvs_preloaded_torn_erase PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
if(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE STREQUAL "zephyr-at-50ed105d")
    target_compile_definitions(test_zephyr_nvs_preloaded_torn_erase PRIVATE ZEPHYR_NVS_PRE_FIX_TREE)
endif()
flash_durability_add_test(regressions.zephyr_nvs.resident_torn_erase
    SOURCE regressions/zephyr_nvs/test_zephyr_nvs_resident_torn_erase.c
    LIBRARIES scan zephyr_nvs_scan_target choice)
target_include_directories(test_zephyr_nvs_resident_torn_erase PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
if(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE STREQUAL "zephyr-at-c387a0dd")
    target_compile_definitions(test_zephyr_nvs_resident_torn_erase PRIVATE ZEPHYR_NVS_PRE_FIX_TREE)
endif()
if(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE MATCHES "^zephyr-at-(1c128d59|c200ff1e)$")
    flash_durability_add_test(regressions.zephyr_nvs.collection_preload_probe
        SOURCE regressions/zephyr_nvs/test_zephyr_nvs_collection_preload_probe.c
        LIBRARIES scan zephyr_nvs_scan_target choice)
endif()
if(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE STREQUAL "zephyr-at-004296ca")
    flash_durability_add_test(regressions.zephyr_nvs.collection_program_cut_probe
        SOURCE regressions/zephyr_nvs/test_zephyr_nvs_collection_program_cut_probe.c
        LIBRARIES scan zephyr_nvs_scan_target choice)
endif()
flash_durability_add_test(regressions.zephyr_settings.torn_length_mount
    SOURCE regressions/zephyr_settings/test_zephyr_settings_torn_length_mount.c
    LIBRARIES scan zephyr_settings_scan_target choice)
flash_durability_add_test(regressions.zephyr_settings.erased_endmarker_accepted
    SOURCE regressions/zephyr_settings/test_zephyr_settings_erased_endmarker_accepted.c
    LIBRARIES scan zephyr_settings_scan_target choice)
flash_durability_add_test(regressions.zephyr_settings.probe_write_over_unsettled_byte
    SOURCE regressions/zephyr_settings/test_zephyr_settings_probe_write_over_unsettled_byte.c
    LIBRARIES scan zephyr_settings_scan_target choice)
flash_durability_add_test(regressions.zephyr_settings.settle_removes_probe_violation
    SOURCE regressions/zephyr_settings/test_zephyr_settings_settle_removes_probe_violation.c
    LIBRARIES scan zephyr_settings_scan_target choice)
flash_durability_add_test(regressions.zephyr_settings.walk_read_budget
    SOURCE regressions/zephyr_settings/test_zephyr_settings_walk_read_budget.c
    LIBRARIES scan zephyr_settings_scan_target choice)
set_tests_properties(regressions.zephyr_settings.walk_read_budget PROPERTIES TIMEOUT 300)
flash_durability_add_test(regressions.zms.recovery_state
    SOURCE regressions/zms/test_zms_recovery_state.c
    LIBRARIES zms_kv workload choice flashsim)
flash_durability_add_test(regressions.zms.remount_data_address
    SOURCE regressions/zms/test_zms_remount_data_address.c
    LIBRARIES zms_kv kvapi flashsim)
flash_durability_add_test(regressions.zms.torn_entry_offset
    SOURCE regressions/zms/test_zms_torn_entry_offset.c
    LIBRARIES maintenance zms_scan_target zms_kv kvapi workload choice flashsim)
flash_durability_add_test(regressions.zms.torn_close_entry_offset
    SOURCE regressions/zms/test_zms_torn_close_entry_offset.c
    LIBRARIES zms_kv kvapi flashsim)
flash_durability_add_test(regressions.zms.write_after_torn_data_write
    SOURCE regressions/zms/test_zms_write_after_torn_data_write.c
    LIBRARIES zms_kv kvapi flashsim choice)
flash_durability_add_test(regressions.levelx.unstable_mapping_words
    SOURCE regressions/levelx/test_levelx_unstable_mapping_words.c
    LIBRARIES scan levelx_scan_target choice)
flash_durability_add_test(regressions.levelx.half_erased_block_header
    SOURCE regressions/levelx/test_levelx_half_erased_block_header.c
    LIBRARIES scan levelx_scan_target choice)
flash_durability_add_test(regressions.levelx.erased_block_first_word
    SOURCE regressions/levelx/test_levelx_erased_block_first_word.c
    LIBRARIES explore scan levelx_scan_target flashsim choice)
flash_durability_add_test(regressions.littlefs.rename_across_pairs_cut
    SOURCE regressions/littlefs/test_littlefs_rename_across_pairs_cut.c
    LIBRARIES littlefs_vendor flashsim choice)
flash_durability_add_test(regressions.littlefs.program_cache_after_refused_rename
    SOURCE regressions/littlefs/test_littlefs_program_cache_after_refused_rename.c
    LIBRARIES littlefs_vendor flashsim choice)
flash_durability_add_test(regressions.littlefs.emubd_program_cache_abort
    SOURCE regressions/littlefs/test_littlefs_emubd_program_cache_abort.c
    LIBRARIES littlefs_emubd_vendor)
flash_durability_add_test(regressions.littlefs.emubd_rename_across_pairs_cut
    SOURCE regressions/littlefs/test_littlefs_emubd_rename_across_pairs_cut.c
    LIBRARIES littlefs_emubd_vendor)
# FlashDB in its POSIX file mode, built for the regressions that cut its file writes. The test that
# uses it wraps the file layer's write call at link time.
add_library(flashdb_file_mode_vendor STATIC
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/src/fdb.c
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/src/fdb_kvdb.c
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/src/fdb_utils.c
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/src/fdb_file.c)
target_include_directories(flashdb_file_mode_vendor SYSTEM PUBLIC
    ${PROJECT_SOURCE_DIR}/tests/regressions/flashdb/file_mode_config
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/inc)
flash_durability_vendor_compile_flags(flashdb_file_mode_vendor)
flash_durability_add_test(regressions.flashdb.file_mode_default_cut
    SOURCE regressions/flashdb/test_flashdb_file_mode_default_cut.c
    LIBRARIES flashdb_file_mode_vendor)
target_link_options(test_flashdb_file_mode_default_cut PRIVATE -Wl,--wrap=_fdb_file_write)
flash_durability_add_test(regressions.esp_idf_nvs.recorded_cuts
    SOURCE regressions/esp_idf_nvs/test_esp_idf_nvs_recorded_cuts.c
    LIBRARIES scan esp_idf_nvs_scan_target esp_idf_nvs_kv workload choice flashsim)
flash_durability_add_test(regressions.littlefs.recorded_cuts
    SOURCE regressions/littlefs/test_littlefs_recorded_cuts.c
    LIBRARIES scan littlefs_scan_target littlefs_kv workload choice flashsim)
flash_durability_add_test(regressions.spiffs.recorded_cuts
    SOURCE regressions/spiffs/test_spiffs_recorded_cuts.c
    LIBRARIES scan spiffs_scan_target spiffs_kv workload choice flashsim)
flash_durability_add_test(regressions.spiffs.explored_cuts
    SOURCE regressions/spiffs/test_spiffs_explored_cuts.c
    LIBRARIES scan spiffs_scan_target choice)
flash_durability_add_test(regressions.spiffs.page_move_cut
    SOURCE regressions/spiffs/test_spiffs_page_move_cut.c
    LIBRARIES maintenance spiffs_scan_target spiffs_kv workload choice flashsim)
target_include_directories(test_spiffs_page_move_cut PRIVATE
    ${PROJECT_SOURCE_DIR}/adapters/spiffs/src)
flash_durability_add_test(regressions.spiffs.check_page_move_cut
    SOURCE regressions/spiffs/test_spiffs_check_page_move_cut.c
    LIBRARIES maintenance spiffs_scan_target spiffs_kv workload choice flashsim)
target_include_directories(test_spiffs_check_page_move_cut PRIVATE
    ${PROJECT_SOURCE_DIR}/adapters/spiffs/src)
flash_durability_add_test(regressions.spiffs.torn_delete_flags_reads
    SOURCE regressions/spiffs/test_spiffs_torn_delete_flags_reads.c
    LIBRARIES maintenance spiffs_scan_target spiffs_kv workload choice flashsim)
target_include_directories(test_spiffs_torn_delete_flags_reads PRIVATE
    ${PROJECT_SOURCE_DIR}/adapters/spiffs/src)
flash_durability_add_test(regressions.esp_idf_nvs.explored_cuts
    SOURCE regressions/esp_idf_nvs/test_esp_idf_nvs_explored_cuts.c
    LIBRARIES scan esp_idf_nvs_scan_target choice)

# The corrupted-image run is a library that the test and the libFuzzer target share.
add_library(open_image_run STATIC fuzz/open_image/open_image_run.c)
target_include_directories(open_image_run PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/open_image)
target_link_libraries(open_image_run PUBLIC flashkv)
flash_durability_enable_warnings(open_image_run)
flash_durability_add_test(fuzz.open_image_run
    SOURCE fuzz/open_image/test_open_image_run.c LIBRARIES open_image_run)
target_include_directories(test_open_image_run PRIVATE ${PROJECT_SOURCE_DIR}/tests)
add_library(open_image_fuzz_entry OBJECT fuzz/open_image/open_image_fuzz.c)
target_link_libraries(open_image_fuzz_entry PUBLIC open_image_run)
flash_durability_enable_warnings(open_image_fuzz_entry)
flash_durability_add_test(fuzz.open_image_entry
    SOURCE fuzz/open_image/test_open_image_fuzz.c LIBRARIES open_image_fuzz_entry)
add_executable(write_open_image_seeds fuzz/open_image/write_open_image_seeds.c)
target_link_libraries(write_open_image_seeds PRIVATE open_image_run)
flash_durability_enable_warnings(write_open_image_seeds)
if(FLASH_DURABILITY_ENABLE_FUZZERS)
    add_executable(open_image_fuzz)
    target_link_libraries(open_image_fuzz PRIVATE open_image_fuzz_entry)
    target_link_options(open_image_fuzz PRIVATE -fsanitize=fuzzer)
    set_target_properties(open_image_fuzz PROPERTIES LINKER_LANGUAGE C)
endif()

flash_durability_add_test(engine.crc32c
    SOURCE engine/test_engine_crc32c.c LIBRARIES flashkv)
target_include_directories(test_engine_crc32c PRIVATE ${PROJECT_SOURCE_DIR}/engine/src
    ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(engine.codec
    SOURCE engine/test_codec.c LIBRARIES flashkv)
target_include_directories(test_codec PRIVATE ${PROJECT_SOURCE_DIR}/engine/src
    ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(engine.format
    SOURCE engine/test_format.c LIBRARIES flashkv)
target_include_directories(test_format PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.anchor_record
    SOURCE engine/test_anchor_record.c LIBRARIES flashkv)
target_include_directories(test_anchor_record PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.anchor_sectors
    SOURCE engine/test_anchor_sectors.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_anchor_sectors PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.format_generated
    SOURCE engine/test_format_generated.c LIBRARIES flashkv)
flash_durability_add_test(engine.operations_packing
    SOURCE engine/test_operations_packing.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_operations_packing PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_include_directories(test_format_generated PRIVATE ${PROJECT_SOURCE_DIR}/engine/src
    ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(engine.series_append
    SOURCE engine/test_series_append.c LIBRARIES flashkv flashkv_kv flashsim choice)
target_include_directories(test_series_append PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.series_format
    SOURCE engine/test_series_format.c LIBRARIES flashkv)
target_include_directories(test_series_format PRIVATE ${PROJECT_SOURCE_DIR}/engine/src
    ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(engine.series_time
    SOURCE engine/test_series_time.c LIBRARIES flashkv)
target_include_directories(test_series_time PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.series_power_cut
    SOURCE engine/test_series_power_cut.c LIBRARIES flashkv flashkv_kv flashsim choice)
target_include_directories(test_series_power_cut PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(engine.store
    SOURCE engine/test_store.c LIBRARIES flashkv_kv flashsim choice)
target_include_directories(test_store PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.transactions
    SOURCE engine/test_transactions.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_transactions PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.full_store
    SOURCE engine/test_full_store.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_full_store PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.compaction
    SOURCE engine/test_compaction.c LIBRARIES flashkv_kv flashsim choice)
target_include_directories(test_compaction PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.failing_sectors
    SOURCE engine/test_failing_sectors.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_failing_sectors PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.iterator
    SOURCE engine/test_iterator.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_iterator PRIVATE ${PROJECT_SOURCE_DIR}/engine/src
    ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(engine.worst_case_cost
    SOURCE engine/test_worst_case_cost.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_worst_case_cost PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.board_worst_case_time
    SOURCE engine/test_board_worst_case_time.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_board_worst_case_time PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
# The engine built a second time with capacities other than its defaults. The adapters keep the
# default capacities, so only a test that reaches the engine through a port of its own links it.
get_target_property(flashkv_sources flashkv SOURCES)
get_target_property(flashkv_source_dir flashkv SOURCE_DIR)
list(TRANSFORM flashkv_sources PREPEND "${flashkv_source_dir}/")
add_library(flashkv_small_capacities STATIC ${flashkv_sources})
target_include_directories(flashkv_small_capacities PUBLIC ${flashkv_source_dir}/include)
target_compile_definitions(flashkv_small_capacities PUBLIC FKV_MAX_KEYS=8U FKV_MAX_KEY_BYTES=8U
    FKV_MAX_VALUE_BYTES=16U FKV_MAX_TRANSACTION_OPERATIONS=2U FKV_MAX_CHAIN_SECTORS=2U)
flash_durability_enable_warnings(flashkv_small_capacities)
flash_durability_add_test(engine.configured_capacities
    SOURCE engine/test_configured_capacities.c LIBRARIES flashkv_small_capacities flashsim)
target_include_directories(test_configured_capacities PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.recovery
    SOURCE engine/test_recovery.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_recovery PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.stored_bit_flip
    SOURCE engine/test_stored_bit_flip.c LIBRARIES flashkv_kv flashsim flash_image_bit_flip)
target_include_directories(test_stored_bit_flip PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.number_range
    SOURCE engine/test_number_range.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_number_range PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.power_cut
    SOURCE engine/test_power_cut.c LIBRARIES flashkv_kv flashsim choice)
target_include_directories(test_power_cut PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.open_snapshot
    SOURCE engine/test_open_snapshot.c LIBRARIES flashkv_kv flashsim choice)
target_include_directories(test_open_snapshot PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.failing_port
    SOURCE engine/test_failing_port.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_failing_port PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.shared_store
    SOURCE engine/test_shared_store.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_shared_store PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(engine.snapshot
    SOURCE engine/test_snapshot.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_snapshot PRIVATE ${PROJECT_SOURCE_DIR}/engine/src
    ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(platforms.store_recover
    SOURCE platforms/programs/test_store_recover.c
    LIBRARIES platform_programs flashkv_kv flashsim)
target_include_directories(test_store_recover PRIVATE ${PROJECT_SOURCE_DIR}/engine/src
    ${PROJECT_SOURCE_DIR}/tests/engine)
flash_durability_add_test(platforms.time_series_program
    SOURCE platforms/programs/test_time_series_program.c
    LIBRARIES platform_programs flashkv_kv flashsim)
target_include_directories(test_time_series_program PRIVATE ${PROJECT_SOURCE_DIR}/engine/src
    ${PROJECT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/tests/engine)
flash_durability_add_test(platforms.shared_store_checks
    SOURCE platforms/programs/test_shared_store_checks.c
    LIBRARIES platform_programs flashkv_kv flashsim)
target_include_directories(test_shared_store_checks PRIVATE ${PROJECT_SOURCE_DIR}/engine/src
    ${PROJECT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/tests/engine)
flash_durability_add_test(platforms.tick_clock
    SOURCE platforms/programs/test_tick_clock.c LIBRARIES platform_programs)
flash_durability_add_test(platforms.decimal_text
    SOURCE platforms/programs/test_decimal_text.c
    LIBRARIES platform_programs)
flash_durability_add_test(platforms.stack_margin
    SOURCE platforms/programs/test_stack_margin.c
    LIBRARIES platform_programs)
flash_durability_add_test(engine.interleaved_readers
    SOURCE engine/test_interleaved_readers.c LIBRARIES flashkv_kv flashsim)
target_include_directories(test_interleaved_readers PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(flashkv.port
    SOURCE adapters/flashkv/test_flashkv_port.c LIBRARIES flashkv_kv)
flash_durability_add_test(flashkv.refused_read
    SOURCE adapters/flashkv/test_flashkv_refused_read.c LIBRARIES flashkv_kv flashsim choice)
flash_durability_add_test(flashkv.kv
    SOURCE adapters/flashkv/test_flashkv_kv.c
    LIBRARIES flashkv_kv workload refmodel oracle flashsim choice)
target_include_directories(test_flashkv_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests/adapters
    ${PROJECT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/tests/engine ${PROJECT_SOURCE_DIR}/engine/src)
flash_durability_add_test(flashkv.maintenance
    SOURCE adapters/flashkv/test_flashkv_maintenance.c
    LIBRARIES flashkv_kv flashsim choice)
flash_durability_add_test(maintenance.run
    SOURCE harness/maintenance/test_maintenance_run.c
    LIBRARIES maintenance flashkv_scan_target flashkv_kv littlefs_scan_target littlefs_kv
              flashdb_scan_target flashdb_kv)
flash_durability_add_test(maintenance.record
    SOURCE harness/maintenance/test_maintenance_record.c
    LIBRARIES maintenance)
flash_durability_add_test(maintenance.sample
    SOURCE harness/maintenance/test_maintenance_sample.c
    LIBRARIES maintenance flashkv_scan_target flashkv_kv)
target_include_directories(test_maintenance_sample PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(maintenance.models
    SOURCE harness/maintenance/test_maintenance_models.c
    LIBRARIES maintenance)
target_include_directories(test_maintenance_models PRIVATE
    ${PROJECT_SOURCE_DIR}/harness/maintenance/src)
flash_durability_add_test(flashkv.scan
    SOURCE adapters/flashkv/test_flashkv_scan.c
    LIBRARIES flashkv_scan_target)
flash_durability_add_test(zephyr_nvs.refused_read
    SOURCE adapters/zephyr_nvs/test_zephyr_nvs_refused_read.c
    LIBRARIES zephyr_nvs_kv flashsim choice)
flash_durability_add_test(zephyr_nvs.kv
    SOURCE adapters/zephyr_nvs/test_zephyr_nvs_kv.c
    LIBRARIES zephyr_nvs_kv workload refmodel oracle flashsim choice)
target_include_directories(test_zephyr_nvs_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests/adapters)
target_include_directories(test_zephyr_nvs_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(zephyr_nvs.scan
    SOURCE adapters/zephyr_nvs/test_zephyr_nvs_scan.c
    LIBRARIES zephyr_nvs_scan_target)
target_include_directories(test_zephyr_nvs_scan PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
target_include_directories(test_zephyr_nvs_scan PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
flash_durability_add_test(zephyr_settings.refused_read
    SOURCE adapters/zephyr_settings/test_zephyr_settings_refused_read.c
    LIBRARIES zephyr_settings_kv flashsim choice)
target_include_directories(test_zephyr_settings_refused_read PRIVATE ${PROJECT_SOURCE_DIR}/adapters/zephyr_settings/src)
flash_durability_add_test(zephyr_settings.kv
    SOURCE adapters/zephyr_settings/test_zephyr_settings_kv.c
    LIBRARIES zephyr_settings_kv workload refmodel oracle flashsim)
target_include_directories(test_zephyr_settings_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests/adapters)
flash_durability_add_test(zephyr_settings.scan
    SOURCE adapters/zephyr_settings/test_zephyr_settings_scan.c
    LIBRARIES zephyr_settings_scan_target)
target_include_directories(test_zephyr_settings_scan PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(levelx.refused_read
    SOURCE adapters/levelx/test_levelx_refused_read.c
    LIBRARIES levelx_kv flashsim choice)
target_include_directories(test_levelx_refused_read PRIVATE ${PROJECT_SOURCE_DIR}/adapters/levelx/src)
flash_durability_add_test(levelx.kv
    SOURCE adapters/levelx/test_levelx_kv.c
    LIBRARIES levelx_kv workload refmodel oracle flashsim choice)
target_include_directories(test_levelx_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests/adapters)
flash_durability_add_test(levelx.scan
    SOURCE adapters/levelx/test_levelx_scan.c
    LIBRARIES levelx_scan_target levelx_kv flashsim)
target_include_directories(test_levelx_scan PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
target_include_directories(test_levelx_scan PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
flash_durability_add_test(spiffs.crc32c
    SOURCE adapters/spiffs/test_crc32c.c LIBRARIES spiffs_kv)
target_include_directories(test_crc32c PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test_parts(spiffs.kv PARTS 4
    SOURCE adapters/spiffs/test_spiffs_kv.c
    LIBRARIES spiffs_kv workload refmodel oracle flashsim)
target_include_directories(test_spiffs_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests/adapters)
target_include_directories(test_spiffs_kv PRIVATE ${PROJECT_SOURCE_DIR}/adapters/spiffs/src)
flash_durability_add_test(spiffs.scan
    SOURCE adapters/spiffs/test_spiffs_scan.c
    LIBRARIES spiffs_scan_target)
target_include_directories(test_spiffs_scan PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
target_include_directories(test_spiffs_scan PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
flash_durability_add_test(spiffs.check_mount
    SOURCE adapters/spiffs/test_spiffs_check_mount.c
    LIBRARIES spiffs_kv flashsim choice)
target_include_directories(test_spiffs_check_mount PRIVATE ${PROJECT_SOURCE_DIR}/adapters/spiffs/src)
flash_durability_add_test(zms.kv
    SOURCE adapters/zms/test_zms_kv.c
    LIBRARIES zms_kv kvapi workload refmodel oracle flashsim)
target_include_directories(test_zms_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests/adapters)
target_include_directories(test_zms_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests)
flash_durability_add_test(zms.scan
    SOURCE adapters/zms/test_zms_scan.c
    LIBRARIES zms_scan_target)
target_include_directories(test_zms_scan PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
target_include_directories(test_zms_scan PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)
flash_durability_add_test(esp_idf_nvs.esp_partition
    SOURCE adapters/esp_idf_nvs/test_esp_partition.c
    LIBRARIES esp_idf_nvs_partition flashsim choice)
flash_durability_add_test(esp_idf_nvs.refused_read
    SOURCE adapters/esp_idf_nvs/test_esp_idf_nvs_refused_read.c
    LIBRARIES esp_idf_nvs_partition flashsim choice)
flash_durability_add_test(esp_idf_nvs.kv
    SOURCE adapters/esp_idf_nvs/test_esp_idf_nvs_kv.c
    LIBRARIES esp_idf_nvs_kv workload refmodel oracle flashsim choice)
target_include_directories(test_esp_idf_nvs_kv PRIVATE ${PROJECT_SOURCE_DIR}/tests
    ${PROJECT_SOURCE_DIR}/tests/adapters)
flash_durability_add_test(esp_idf_nvs.scan
    SOURCE adapters/esp_idf_nvs/test_esp_idf_nvs_scan.c
    LIBRARIES esp_idf_nvs_scan_target)
target_include_directories(test_esp_idf_nvs_scan PRIVATE ${PROJECT_SOURCE_DIR}/harness/scan/src)
target_include_directories(test_esp_idf_nvs_scan PRIVATE ${PROJECT_SOURCE_DIR}/tests/harness/scan)

# Footprint measurement: the test of the allocation counters and the scripts that read and write the records.
flash_durability_add_test(footprint.heap_wrap
    SOURCE scripts/footprint/test_heap_wrap.c LIBRARIES footprint_heap_wrap)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME footprint.stack_depth
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_stack_depth.py)
add_test(NAME footprint.record
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/footprint/test_footprint_record.py)
add_test(NAME third_party.compile_flags
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_third_party_compile_flags.py
        ${CMAKE_BINARY_DIR}/compile_commands.json)

# The analysis of the comparison: the record reader, the integer summaries, the Markdown tables and the
# pgfplots charts.
add_test(NAME analysis.records
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_records.py)
add_test(NAME analysis.boundary_store_grades
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_boundary_store_grades.py)
add_test(NAME analysis.verdicts
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_verdicts.py)
add_test(NAME analysis.study_cells
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_study_cells.py)
add_test(NAME analysis.recall_table
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_recall_table.py)
add_test(NAME analysis.recall_run
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_recall_run.py)
add_test(NAME analysis.summary
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_summary.py)
add_test(NAME analysis.markdown
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_markdown.py)
add_test(NAME analysis.comparison_tables
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_comparison_tables.py)
add_test(NAME analysis.progress_tables
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_progress_tables.py)
add_test(NAME analysis.footprint_tables
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_footprint_tables.py)
add_test(NAME analysis.durability_tables
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_durability_tables.py)
add_test(NAME analysis.charts
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_charts.py)
add_test(NAME analysis.results_board
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_results_board.py)
add_test(NAME analysis.run_analysis
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_run_analysis.py)
add_test(NAME analysis.call_sites
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_call_sites.py
            $<TARGET_FILE:call_stack_probe> $<TARGET_FILE:check_double_reads>)
add_test(NAME analysis.double_read_sites
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/analysis/test_double_read_sites.py
            $<TARGET_FILE:check_double_reads>)

# The double-read tool, run end to end, with the call sites of its records.
add_test(NAME tools.check_double_reads
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_check_double_reads.py
            $<TARGET_FILE:check_double_reads>)
add_test(NAME tools.explore_double_reads
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_explore_double_reads.py
            $<TARGET_FILE:explore_double_reads>)
add_test(NAME tools.run_degradation
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_run_degradation.py
            $<TARGET_FILE:run_degradation>)
add_test(NAME tools.run_nested_sweep
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_run_nested_sweep.py
            $<TARGET_FILE:run_nested_sweep>)
add_test(NAME tools.run_scan_pre_programming
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_run_scan_pre_programming.py
            $<TARGET_FILE:run_scan>)
add_test(NAME tools.replay_scan_pre_programming
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_replay_scan_pre_programming.py
            $<TARGET_FILE:replay_scan>)
add_test(NAME tools.shrink_choices_pre_programming
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_shrink_choices_pre_programming.py
            $<TARGET_FILE:shrink_choices>)
add_test(NAME tools.run_maintenance
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_run_maintenance.py
            $<TARGET_FILE:run_maintenance>)
add_test(NAME tools.replay_maintenance
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_replay_maintenance.py
            $<TARGET_FILE:replay_maintenance> $<TARGET_FILE:run_maintenance>)
add_test(NAME tools.run_exploration_progress
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_run_exploration_progress.py
            $<TARGET_FILE:run_exploration>)
add_test(NAME tools.replay_exploration
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_replay_exploration.py
            $<TARGET_FILE:replay_exploration> $<TARGET_FILE:run_exploration>)
add_test(NAME tools.run_endurance
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_run_endurance.py
            $<TARGET_FILE:run_endurance>)
add_test(NAME maintenance.run_expected_values
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_maintenance_run_expected_values.py)
add_test(NAME check.quick_changed_files
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_quick_changed_files.py)
add_test(NAME graded_matrix.driver
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_graded_matrix.sh)
flash_durability_add_test(demo.sample_iot
    SOURCE demo/sample_iot/test_sample_iot.c
    LIBRARIES sample_iot flashkv_kv flashsim)
add_test(NAME demo.unstable_bit COMMAND $<TARGET_FILE:unstable_bit_demo>)
add_test(NAME demo.sample_iot_output COMMAND $<TARGET_FILE:sample_iot_demo>)
set_tests_properties(demo.sample_iot_output PROPERTIES
    PASS_REGULAR_EXPRESSION "sensor readings: 24, events: 6")
set_tests_properties(demo.unstable_bit PROPERTIES
    PASS_REGULAR_EXPRESSION "flashdb cut 156: cut_triggered=1 violation_rule=cut_partial_value")
flash_durability_add_test(demo.unstable_bit_compare
    SOURCE demo/unstable_bit/test_unstable_bit_compare.c
    LIBRARIES unstable_bit_compare scan)

# The first-fit heap of the ESP32 FreeRTOS build has no RTOS dependency, so its tests run on the host.
add_library(heap_first_fit STATIC ${PROJECT_SOURCE_DIR}/platforms/freertos/xtensa-esp-idf/heap_first_fit.c)
target_include_directories(heap_first_fit PUBLIC ${PROJECT_SOURCE_DIR}/platforms/freertos/xtensa-esp-idf)
flash_durability_add_test(platforms.heap_first_fit
    SOURCE platforms/freertos/xtensa-esp-idf/test_heap_first_fit.c
    LIBRARIES heap_first_fit)
target_include_directories(test_heap_first_fit PRIVATE ${PROJECT_SOURCE_DIR}/tests)
