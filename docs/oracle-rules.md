# Oracle Rules

The oracle compares a store adapter with independent, owned reference models. Each check reports
whether the store violates a rule, returns an operational error, or satisfies the rule.

| Rule | Check |
|---|---|
| Confirmed write missing | Every key present in the expected model returns the exact expected value; a stored value longer than the model's largest value is a mismatch. |
| Ghost value | A tracked key absent from the expected model remains absent from the store. |
| Cut partial value | After one interrupted update, the full store matches either the state before the update or the state after it, judged on one read of each key. |
| Transaction partial | After one interrupted group of changes, such as the commit of a transaction, the full store matches either the complete state before the group or the complete state after it; the two states may differ at any keys. It is judged on one read of each key. |
| Deleted key resurrected | A deleted key remains absent after recovery. |
| Recovery not writable | A probe key that the workload never wrote is absent after recovery (otherwise a ghost value), and can be written with a value of at least one byte, read back, and removed. |
| Mount divergence | Two mounts of the same flash image return the same values for the tracked key universe. A value too long for the universe differs from one that fits; two such values cannot be compared and are a store error. |

`oracle_rule_name` gives the name that the records write for a rule: `confirmed_write_missing`,
`ghost_value`, `cut_partial_value`, `deleted_key_resurrected`, `recovery_not_writable`,
`mount_divergence` and `transaction_partial`.

A check that ends without a verdict returns a status other than OK and VIOLATION, and the records
name it with `oracle_failure_rule_name`. A call of the store that fails during a check, which is a STORE_ERROR, is
the rule `store_error_during_check`: it is a result of the store. A check that cannot run, which is an
INVALID_ARGUMENT or a NO_MEMORY, is `oracle_check_not_run`: it says nothing about the store, so the
analysis leaves its cell not measured.

The reference model owns key and value bytes and preserves absent keys as tracked entries. This lets
the ghost-value and deleted-key checks distinguish an unknown key from a previously removed key.
The cut-atomicity check first verifies that the before and after models differ only at the target
key. It does not accept partial bytes, extra values, or loss of unrelated keys.

The cut-atomicity and group-atomicity checks judge one observation. Each key that either model
tracks is read once, the keys of the before model in their order and then the keys that only the
after model tracks, and that one set of reads is compared with the before state and with the after
state. A key that a store reads at different values on repeated reads, as an unstable byte does, is
judged on the one read that it gets: a read that matches only the before state and a second read that
matches only the after state are never combined into a violation. A read that fails ends the
comparison with a state as a store error when the comparison reaches that key, and the other keys
are still read once.

The checks are library utilities; an experiment selects the rules that match its operation and
recovery protocol. `tests/harness/oracle/test_oracle.c` contains a deliberately invalid store state for each
rule and verifies that the corresponding check detects it.
