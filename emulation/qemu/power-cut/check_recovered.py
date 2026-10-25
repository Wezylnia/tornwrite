"""Checks the state that a recovery run read after a power cut against the log of the workload.

The workload logs "state <count> <model>" before operation number count, and "ack <count>" when that
operation is acknowledged. The recovered model must equal the model after the last acknowledged
operation, or the model after the operation in progress, which the log may hold without its
acknowledgement. Usage: check_recovered.py LOG RECOVERED. The script prints the match and exits 0 when
the state matches; otherwise it exits 1 with the reason.
"""

import sys

EMPTY_MODEL = " ".join(f"{key}=-" for key in "abcdefghi")


def read_log(path):
    """Returns the model of each logged state by its count, and the count of the last acknowledgement."""
    states = {}
    acknowledged = 0
    with open(path, encoding="ascii") as log:
        for line in log:
            fields = line.rstrip("\n").split(" ", 2)
            if fields[0] == "state" and len(fields) == 3:
                states[int(fields[1])] = fields[2]
            elif fields[0] == "ack" and len(fields) == 2:
                acknowledged = int(fields[1])
            else:
                sys.exit(f"FAIL: the workload logged {line.rstrip()!r}")
    return states, acknowledged


def read_recovered(path):
    """Returns the model that the recovery run printed."""
    with open(path, encoding="ascii") as output:
        lines = output.read().splitlines()
    if len(lines) != 1 or not lines[0].startswith("recovered "):
        sys.exit(f"FAIL: the recovery printed {lines!r}")
    return lines[0][len("recovered "):]


def main(log_path, recovered_path):
    states, acknowledged = read_log(log_path)
    recovered = read_recovered(recovered_path)
    if acknowledged in states:
        acknowledged_model = states[acknowledged]
    elif acknowledged == 0:
        acknowledged_model = EMPTY_MODEL
    else:
        sys.exit(f"FAIL: operation {acknowledged} is acknowledged without a logged state")
    last_count = max(states, default=0)
    if last_count > acknowledged + 1:
        sys.exit(f"FAIL: state {last_count} is logged after acknowledgement {acknowledged}")
    if recovered == acknowledged_model:
        return f"recovered state matches acknowledged operation {acknowledged}"
    if last_count > acknowledged and recovered == states[last_count]:
        return f"recovered state matches pending operation {last_count}"
    sys.exit(f"FAIL: recovered {recovered!r}; acknowledged operation {acknowledged} holds "
             f"{acknowledged_model!r}")


if __name__ == "__main__":
    print(main(sys.argv[1], sys.argv[2]))
