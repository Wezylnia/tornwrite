---- MODULE anchor_commit ----
(* Anchor and commit protocol of the flash key-value engine, with its rules as constants of this
   module, so that the model can also be checked with a rule switched off. Each step is one
   flash-level action of the store. A step completes, is cut by a power loss (the store must open
   again), or fails (its call returns an error, and the store goes on or closes as the rules below
   say). A torn anchor slot reads erased or torn, chosen by each open. *)
EXTENDS Naturals, FiniteSets

CONSTANTS
    D,              \* data sectors in the pool: the sector count of the geometry minus two
    L,              \* chain limit: sectors in one chain
    A,              \* anchor slots in one anchor sector
    MaxWrites,      \* bound on the writes started
    SkipSlot,       \* TRUE: an open leaves one empty slot after its last used slot
    ReadBackClear,  \* TRUE: the unanchored flag clears only when the appended anchor reads back valid
    TornWalk,       \* TRUE: a torn anchor slot does not force the full scan
    GuardSwitch,    \* TRUE: a switch erases the active anchor sector in place when it holds no newest
                    \*   valid anchor; FALSE: a switch always erases the other anchor sector
    AckNeedsAnchor, \* TRUE: a snapshot returns OK only when its own anchor is valid
    CapSpan,        \* TRUE: the sequence span is capped at D - 1
    CapWalk         \* TRUE: a walk joins only the sectors numbered within W of its anchor

W == IF CapSpan /\ D - 1 < 2 * L + 2 THEN D - 1 ELSE 2 * L + 2

DataSecs == 0 .. (D - 1)
AnchorSecs == {0, 1}
SlotIdx == 0 .. (A - 1)

Nxt(i) == IF i + 1 = D THEN 0 ELSE i + 1
Mod(x) == x - D * (x \div D)
Other(a) == 1 - a
EmptySlot == [st |-> "E", seq |-> 0, idx |-> 0]

MaxOf(S) == IF S = {} THEN 0 ELSE CHOOSE x \in S : \A y \in S : y <= x

VARIABLES
    ds,             \* data sector: [seq, st, snap]; st is "E" erased, "P" partly written, "D" complete
    an,             \* anchor slot: [st, seq, idx]; st is "E" erased, "V" valid, "T" torn
    act,            \* active anchor sector (RAM)
    used,           \* slots of the active anchor sector in use (RAM)
    anchSeq,        \* sequence of the newest anchor the store appended or opened (RAM)
    unanch,         \* the unanchored flag (RAM)
    nextSeq,        \* next sequence number to assign (RAM)
    nextFree,       \* next data sector to allocate (RAM)
    chainLen,       \* sectors of the live chain, the snapshot included (RAM)
    snapSeq,        \* sequence of the newest committed snapshot (RAM)
    snapIdx,        \* data sector of that snapshot (RAM)
    commitUnanch,   \* the unanchored flag at the COMMIT of the pending snapshot (RAM)
    pend,           \* a snapshot is complete and waits for its anchor (RAM)
    openSnap,       \* the snapshot that an open writes is still to be written and anchored (RAM)
    crashed,        \* a power loss stopped the last step, or the store was closed; it must open
    acked,          \* sequence numbers of the writes that returned OK (ghost)
    writes,         \* writes started (bound)
    rec,            \* sequence numbers the last open applied (ghost)
    fb              \* the last open used the full scan (ghost)

vars == << ds, an, act, used, anchSeq, unanch, nextSeq, nextFree, chainLen, snapSeq, snapIdx,
           commitUnanch, pend, openSnap, crashed, acked, writes, rec, fb >>

Init ==
    /\ ds = [i \in DataSecs |-> [seq |-> 0, st |-> "E", snap |-> FALSE]]
    /\ an = [a \in AnchorSecs |-> [k \in SlotIdx |->
                IF a = 0 /\ k = 0 THEN [st |-> "V", seq |-> 0, idx |-> 0] ELSE EmptySlot]]
    /\ act = 0
    /\ used = 1
    /\ anchSeq = 0
    /\ unanch = FALSE
    /\ nextSeq = 1
    /\ nextFree = 0
    /\ chainLen = 0
    /\ snapSeq = 0
    /\ snapIdx = 0
    /\ commitUnanch = FALSE
    /\ pend = FALSE
    /\ openSnap = FALSE
    /\ crashed = FALSE
    /\ acked = {}
    /\ writes = 0
    /\ rec = {}
    /\ fb = FALSE

(* ---------- reading the anchors and the walk of an open ---------- *)

Valid == { p \in AnchorSecs \X SlotIdx : an[p[1]][p[2]].st = "V" }
TornExists == \E a \in AnchorSecs, k \in SlotIdx : an[a][k].st = "T"
Newest == CHOOSE p \in Valid : \A q \in Valid : an[q[1]][q[2]].seq <= an[p[1]][p[2]].seq
Older == Valid \ {Newest}
Prev == CHOOSE q \in Older : \A r \in Older : an[r[1]][r[2]].seq <= an[q[1]][q[2]].seq
NewestInAct == Valid /= {} /\ Newest[1] = act

SeqOf(p) == an[p[1]][p[2]].seq
IdxOf(p) == an[p[1]][p[2]].idx

Matches(i, e) == ds[i].st = "D" /\ ds[i].seq = e

RECURSIVE Walk(_, _, _)
Walk(cur, e, steps) ==
    IF steps = 0 THEN {}
    ELSE IF Matches(cur, e) THEN {e} \cup Walk(Nxt(cur), e + 1, steps - 1)
    ELSE {}

RECURSIVE StopsOnWritten(_, _, _)
StopsOnWritten(cur, e, steps) ==
    IF steps = 0 THEN FALSE
    ELSE IF Matches(cur, e) THEN StopsOnWritten(Nxt(cur), e + 1, steps - 1)
    ELSE ds[cur].st /= "E"

StartExp(p) == IF SeqOf(p) = 0 THEN 1 ELSE SeqOf(p)

\* The most sectors that the walk of anchor p may join: those numbered from StartExp(p) to
\* SeqOf(p) + W when CapWalk is set, and never more than the data sectors.
WalkSteps(p) == IF CapWalk /\ SeqOf(p) + W + 1 - StartExp(p) < D
                THEN SeqOf(p) + W + 1 - StartExp(p)
                ELSE D

\* The empty store (sequence 0) is found without a sector: nothing is acknowledged yet.
FoundAt(p) == SeqOf(p) = 0 \/ Matches(IdxOf(p), SeqOf(p))

FullApplied == { ds[i].seq : i \in { j \in DataSecs : ds[j].st = "D" } }

WalkResult(p) == [ap |-> Walk(IdxOf(p), StartExp(p), WalkSteps(p)),
                  fb |-> FALSE,
                  st |-> StopsOnWritten(IdxOf(p), StartExp(p), WalkSteps(p)),
                  p |-> p]

FullResult == [ap |-> FullApplied, fb |-> TRUE, st |-> FALSE, p |-> <<0, 0>>]

\* The result of an open. A torn slot read as torn (tr) sends the open to the full scan unless
\* TornWalk is set. The newest anchor is tried first, then the previous one.
ResultOf(tr) ==
    IF Valid = {} \/ (tr /\ TornExists /\ ~TornWalk) THEN FullResult
    ELSE IF FoundAt(Newest) THEN WalkResult(Newest)
    ELSE IF Older /= {} /\ FoundAt(Prev) THEN WalkResult(Prev)
    ELSE FullResult

NonEmpty(a, k, tr) == an[a][k].st = "V" \/ (an[a][k].st = "T" /\ tr)
LastCount(a, tr) == MaxOf({ k + 1 : k \in { j \in SlotIdx : NonEmpty(a, j, tr) } })
UsedAfterOpen(a, tr) ==
    LET c == LastCount(a, tr) + (IF SkipSlot /\ LastCount(a, tr) > 0 THEN 1 ELSE 0)
    IN IF c > A THEN A ELSE c

SnapSeqs == { ds[i].seq : i \in { j \in DataSecs : ds[j].st = "D" /\ ds[j].snap } }
LastSnapIn(S) == MaxOf(S \cap SnapSeqs)

(* ---------- the steps of the store ---------- *)

Write ==
    /\ ~crashed /\ ~pend /\ writes < MaxWrites /\ (openSnap \/ nextSeq - anchSeq <= W)
    /\ LET n == nextSeq
           s == nextFree
           snap == (chainLen = 0) \/ (chainLen >= L) \/ unanch \/ openSnap
       IN \/ /\ ds' = [ds EXCEPT ![s] = [seq |-> n, st |-> "D", snap |-> snap]]
             /\ nextSeq' = n + 1
             /\ nextFree' = Nxt(s)
             /\ writes' = writes + 1
             /\ chainLen' = IF snap THEN 1 ELSE chainLen + 1
             /\ snapSeq' = IF snap THEN n ELSE snapSeq
             /\ snapIdx' = IF snap THEN s ELSE snapIdx
             /\ commitUnanch' = IF snap THEN unanch ELSE commitUnanch
             /\ pend' = snap
             /\ acked' = IF snap THEN acked ELSE acked \cup {n}
             /\ UNCHANGED << an, act, used, anchSeq, unanch, openSnap, crashed, rec, fb >>
          \/ \* a power cut in the erase (sequence 0) or in the header and records (sequence n)
             /\ \E e \in {0, n} :
                  ds' = [ds EXCEPT ![s] = [seq |-> e, st |-> "P", snap |-> snap]]
             /\ crashed' = TRUE
             /\ writes' = writes + 1
             /\ UNCHANGED << an, act, used, anchSeq, unanch, nextSeq, nextFree, chainLen,
                             snapSeq, snapIdx, commitUnanch, pend, openSnap, acked, rec, fb >>
          \/ \* a failed program: the sector is partly written and the write returns an error;
             \* a failed snapshot that an open writes closes the open
             /\ ds' = [ds EXCEPT ![s] = [seq |-> n, st |-> "P", snap |-> snap]]
             /\ unanch' = TRUE
             /\ crashed' = IF openSnap THEN TRUE ELSE crashed
             /\ nextSeq' = n + 1
             /\ nextFree' = Nxt(s)
             /\ writes' = writes + 1
             /\ UNCHANGED << an, act, used, anchSeq, chainLen, snapSeq, snapIdx, commitUnanch,
                             pend, openSnap, acked, rec, fb >>

\* Appends the anchor (sq, si) of a snapshot at the next slot. A full active sector is switched first.
\* With GuardSwitch, the switch erases the active sector in place when it holds no newest valid anchor,
\* so the newest valid anchor is never erased. Without GuardSwitch the other sector is erased.
AppendStep(sq, si) ==
    LET NeedSw == used >= A
        InPlace == NeedSw /\ GuardSwitch /\ ~NewestInAct
        Tact == IF NeedSw /\ ~InPlace THEN Other(act) ELSE act
        Tk == IF NeedSw THEN 0 ELSE used
        erased == IF NeedSw THEN [an EXCEPT ![Tact] = [k \in SlotIdx |-> EmptySlot]] ELSE an
        done == [erased EXCEPT ![Tact][Tk] = [st |-> "V", seq |-> sq, idx |-> si]]
        torn == [erased EXCEPT ![Tact][Tk] = [st |-> "T", seq |-> 0, idx |-> 0]]
        AckOK == ~commitUnanch /\ ~AckNeedsAnchor /\ ~openSnap
    IN \/ \* the program returns OK and the slot reads valid
          /\ an' = done
          /\ act' = Tact
          /\ used' = Tk + 1
          /\ anchSeq' = sq
          /\ unanch' = FALSE
          /\ acked' = acked \cup {sq}
          /\ pend' = FALSE
          /\ openSnap' = FALSE
          /\ crashed' = crashed
          /\ UNCHANGED << ds, nextSeq, nextFree, chainLen, snapSeq, snapIdx, commitUnanch,
                          writes, rec, fb >>
       \/ \* a power cut in the program of the slot
          /\ an' = torn
          /\ act' = Tact
          /\ used' = Tk + 1
          /\ crashed' = TRUE
          /\ UNCHANGED << ds, anchSeq, unanch, nextSeq, nextFree, chainLen, snapSeq, snapIdx,
                          commitUnanch, pend, openSnap, acked, writes, rec, fb >>
       \/ \* a power cut in the erase of the target anchor sector: no slot changes
          /\ NeedSw
          /\ crashed' = TRUE
          /\ UNCHANGED << ds, an, act, used, anchSeq, unanch, nextSeq, nextFree, chainLen,
                          snapSeq, snapIdx, commitUnanch, pend, openSnap, acked, writes, rec, fb >>
       \/ \* a program over an unstable slot returns OK, and the slot then reads torn; without
          \* a read-back the store takes the anchor as appended
          /\ ~ReadBackClear /\ ~NeedSw /\ an[act][used].st = "T"
          /\ an' = torn
          /\ act' = Tact
          /\ used' = Tk + 1
          /\ anchSeq' = sq
          /\ unanch' = FALSE
          /\ acked' = acked \cup {sq}
          /\ pend' = FALSE
          /\ openSnap' = FALSE
          /\ crashed' = crashed
          /\ UNCHANGED << ds, nextSeq, nextFree, chainLen, snapSeq, snapIdx, commitUnanch,
                          writes, rec, fb >>
       \/ \* a failed program: the slot is partly written and the flag is set; a snapshot
          \* returns OK only when AckOK holds, and otherwise closes the store
          /\ an' = torn
          /\ act' = Tact
          /\ used' = Tk + 1
          /\ unanch' = TRUE
          /\ crashed' = IF commitUnanch \/ AckNeedsAnchor \/ openSnap THEN TRUE
                        ELSE crashed
          /\ acked' = IF AckOK THEN acked \cup {sq} ELSE acked
          /\ pend' = FALSE
          /\ UNCHANGED << ds, anchSeq, nextSeq, nextFree, chainLen, snapSeq, snapIdx,
                          commitUnanch, openSnap, writes, rec, fb >>

\* A write that would number a sector more than W above the newest anchor closes the store with no
\* flash step; the store must open. The snapshot of an open is numbered W + 1 above the newest anchor
\* and does not check the span; its own anchor then becomes the newest.
SpanClose ==
    /\ ~crashed /\ ~pend /\ ~openSnap /\ nextSeq - anchSeq > W
    /\ crashed' = TRUE
    /\ UNCHANGED << ds, an, act, used, anchSeq, unanch, nextSeq, nextFree, chainLen, snapSeq,
                    snapIdx, commitUnanch, pend, openSnap, acked, writes, rec, fb >>

SnapAnchor ==
    /\ ~crashed /\ pend
    /\ AppendStep(snapSeq, snapIdx)

\* An open reads both anchor sectors with the torn slots read as torn or as erased, takes the
\* newest walk, numbers its sectors from the anchor, and then writes and anchors its own snapshot.
Open ==
    \E tr \in BOOLEAN :
        LET r == ResultOf(tr)
        IN /\ act' = IF Valid = {} THEN 0 ELSE Newest[1]
           /\ used' = IF Valid = {} THEN UsedAfterOpen(0, tr) ELSE UsedAfterOpen(Newest[1], tr)
           /\ anchSeq' = IF Valid = {} THEN 0 ELSE SeqOf(Newest)
           /\ unanch' = r.st
           /\ nextSeq' = IF r.fb THEN MaxOf(r.ap) + 1 ELSE SeqOf(Newest) + W + 1
           /\ nextFree' = IF r.fb THEN 0 ELSE Mod(IdxOf(r.p) + Cardinality(r.ap))
           /\ chainLen' = Cardinality({ x \in r.ap : x >= LastSnapIn(r.ap) })
           /\ snapSeq' = LastSnapIn(r.ap)
           /\ snapIdx' = IF LastSnapIn(r.ap) = 0 THEN 0
                         ELSE CHOOSE i \in DataSecs : ds[i].st = "D" /\ ds[i].snap
                                                       /\ ds[i].seq = LastSnapIn(r.ap)
           /\ commitUnanch' = FALSE
           /\ pend' = FALSE
           /\ openSnap' = TRUE
           /\ crashed' = FALSE
           /\ rec' = r.ap
           /\ fb' = r.fb
           /\ UNCHANGED << ds, an, writes, acked >>

Next == Write \/ SpanClose \/ SnapAnchor \/ Open

Spec == Init /\ [][Next]_vars

(* ---------- properties ---------- *)

\* No open needs the full scan on an image that the store produced.
NoFallback == \A tr \in BOOLEAN : ~ResultOf(tr).fb

\* Two opens of the same flash give the same content, whatever the torn slots read as.
Idempotent == ResultOf(TRUE).ap = ResultOf(FALSE).ap /\ ResultOf(TRUE).fb = ResultOf(FALSE).fb

\* The newest acknowledged write is recovered, whatever the torn slots read as.
LatestAcked == \A tr \in BOOLEAN : MaxOf(acked) <= MaxOf(ResultOf(tr).ap)

\* No sequence number is held by two data sectors.
UniqueSeq == \A i, j \in DataSecs : (ds[i].seq /= 0 /\ ds[i].seq = ds[j].seq) => i = j

====
