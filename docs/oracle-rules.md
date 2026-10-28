# Oracle Rules

The oracle compares a store adapter with independent, owned reference models. Each check reports
whether the store violates a rule, returns an operational error, or satisfies the rule.

| Rule | Check |
|---|---|
| Confirmed write missing | Every key present in the expected model returns the exact expected value; a stored value longer than the model's largest value is a mismatch. |
| Ghost value | A tracked key absent from the expected model remains absent from the store. |
| Cut partial value | After one interrupted update, the full store matches either the state before the update or the state after it. |
| Transaction partial | After one interrupted group of changes, such as the commit of a transaction, the full store matches either the complete state before the group or the complete state after it; the two states may differ at any keys. |
| Deleted key resurrected | A deleted key remains absent after recovery. |
| Recovery not writable | A probe key that the workload never wrote is absent after recovery (otherwise a ghost value), and can be written with a value of at least one byte, read back, and removed. |
| Mount divergence | Two mounts of the same flash image return the same values for the tracked key universe. A value too long for the universe differs from one that fits; two such values cannot be compared and are a store error. |

`oracle_rule_name` gives the name that the records write for a rule: `confirmed_write_missing`,
`ghost_value`, `cut_partial_value`, `deleted_key_resurrected`, `recovery_not_writable`,
`mount_divergence` and `transaction_partial`.

The reference model owns key and value bytes and preserves absent keys as tracked entries. This lets
the ghost-value and deleted-key checks distinguish an unknown key from a previously removed key.
The cut-atomicity check first verifies that the before and after models differ only at the target
key. It does not accept partial bytes, extra values, or loss of unrelated keys.

The checks are library utilities; an experiment selects the rules that match its operation and
recovery protocol. `tests/harness/oracle/test_oracle.c` contains a deliberately invalid store state for each
rule and verifies that the corresponding check detects it.
