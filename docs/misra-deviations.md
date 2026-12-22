# MISRA C:2012 Deviations

The engine sources (`engine/src`) are checked with the MISRA C:2012 addon of cppcheck in the `misra`
step of `scripts/check.sh`. Every finding is fixed in the code, except for the three rules below,
which the step suppresses for the whole engine. All three are advisory; the engine deviates from no
required or mandatory rule.

| Rule | Category | What the engine does | Reason |
|---|---|---|---|
| 8.7 | Advisory | The public `fkv_*` functions keep external linkage although each is referenced only in the file that defines it. | They are the engine's public interface (the headers in `engine/include/flashkv/`). Their callers, the adapter, the tests and applications, are outside `engine/src`, so the addon sees no second reference. |
| 12.1 | Advisory | Comparisons inside `&&` and `\|\|` chains, and the condition of `?:`, have no extra parentheses. | The precedence of a comparison inside a logical operator is not ambiguous, and parenthesising every comparison pushes the conditions past the line limit. The mixtures that do invite mistakes, `&&` inside `\|\|`, a comparison as the operand of a bitwise operator, and an assignment used as a condition, are reported by `-Wparentheses`, which `-Wall` enables and `-Werror` makes an error. |
| 15.5 | Advisory | Functions return early after checks of their arguments and state. | Early returns keep each function within the 50-line and three-level nesting limits that clang-tidy enforces. No engine function holds a resource that a single exit would have to release. |

The addon reports by rule number only; it is run without the rule texts, which are not
redistributable.
