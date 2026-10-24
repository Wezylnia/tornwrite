# Flash Fault Model

## Scope

Version 1 models a uniform-geometry NOR device with explicit, reproducible choices for power interruption. It is a software abstraction, not a calibrated probability model for a particular chip. Every nondeterministic outcome comes from the `choice` module and can be recorded and replayed.

The generic NOR profile uses an erased value of `0xFF`, a sector erase unit, and programming whose completed result is `old_byte AND requested_byte`. This describes the normal NOR operation; it does not claim that every device has identical program restrictions or interruption behavior. [Infineon, NOR Flash FAQs](https://community.infineon.com/t5/Knowledge-Base-Articles/NOR-Flash-FAQs/ta-p/255345) and [How Erase Operation Works in NOR Flash](https://community.infineon.com/t5/Knowledge-Base-Articles/How-Erase-Operation-Works-in-NOR-Flash/ta-p/251756) describe the erased state, programming direction, sector erase, and interruption handling for Infineon device families.

## Evidence and limits

| Source | Device and evidence | Model use |
|---|---|---|
| [Tseng, Grupp, and Swanson, DAC 2011](https://doi.org/10.1145/2024724.2024733) | Power-cut measurements on 11 raw NAND devices: six SLC and five MLC. Program error rates were non-monotonic. Interrupted program data was more susceptible to read disturb or retention loss on some devices. Interrupted erase reduced the reliability of a later program on tested SLC and MLC devices. | Supports torn-operation, later-read instability, and weak-after-erase fault classes. Quantitative rates apply only to the tested NAND devices. |
| [Macronix AN0340, Managing the Effects of an Unexpected Power Loss on NAND Flash Program and Erase Operations](https://www.macronix.com/Lists/ApplicationNote/Attachments/1921/AN0340V1-Preparing%20NAND%20Flash%20for%20an%20Unexpected%20Power%20Loss.pdf) | Manufacturer guidance for SLC NAND. An interrupted operation may appear correct on an initial read while affected cells later read intermittently incorrectly; the affected page or block should be treated as invalid. | Supports the unstable-read abstraction. It does not establish a per-read probability or a NOR bit distribution. |
| [Infineon, NOR Flash FAQs](https://community.infineon.com/t5/Knowledge-Base-Articles/NOR-Flash-FAQs/ta-p/255345) | Manufacturer guidance says the target area can become unstable after interrupted program or erase and recommends erasing and rewriting it. | Supports limiting the affected region and treating it as requiring erase before reuse. It does not specify exact partial bit patterns. |
| [Infineon, How Erase Operation Works in NOR Flash](https://community.infineon.com/t5/Knowledge-Base-Articles/How-Erase-Operation-Works-in-NOR-Flash/ta-p/251756) | Describes multiple erase phases and indeterminate reads after abrupt interruption; it recommends erasing the sector again before normal operation. | Supports the torn-erase region and weak-sector states. Device-specific details remain profile parameters. |
| [Poudel, Ray, and Milenković, ACM TECS 20(3), Article 26, 2021](https://doi.org/10.1145/3448271) | Peer-reviewed measurement on the internal NOR flash of three TI MSP430F5438 microcontrollers. A programmed segment is erased, and the erase is aborted after a chosen delay by the flash controller's emergency-exit bit; the segment is then read repeatedly. Some bits read `0` on some reads and `1` on others; over 12 segments, such unstable bits never exceeded 2% of a segment's bits. The interruption is an abort by software with the supply up, not a power cut. | Supports read-to-read unstable bits after an interrupted erase on MCU NOR flash, the per-read rule of the torn-erase and unstable-read rows. Its 2% is a value of one part and one interruption method, not a model parameter. |
| [Zephyr pull request 103452](https://github.com/zephyrproject-rtos/zephyr/pull/103452) | Field report from power-loss stress tests on ETOX/SONOS NOR flash of GD and PUYA parts, in which a program is interrupted by a write, a suspend and an immediate reset. An NVS sector-close entry whose program was interrupted reads as not erased on the first read after the reboot and as erased on a later read. A practitioner's observation in a code review, without a published method or rates. | Supports read-to-read unstable bits after an interrupted program on NOR flash, the per-read rule of the torn-program and unstable-read rows. It gives no bit pattern, rate or timing. |
| [Linux UBI media definitions](https://github.com/torvalds/linux/blob/master/drivers/mtd/ubi/ubi-media.h) | UBI documents eraseblocks that may retain unstable bits after an unclean reboot during erase. | Corroborates the software need to identify and avoid unstable eraseblocks; it is not a physical NOR measurement. |

The quantitative power-cut results above are NAND results, the one NOR measurement interrupts an erase by software, not by a power cut, and the NOR power-loss report gives no rates. They are not used as NOR probabilities or as evidence that every NOR device exhibits the same failure mode. The per-read choice, the bit-level torn-operation choices, and the weak-sector transition are deliberately conservative abstractions. The model has not been calibrated on physical hardware.

## Faults

| Fault | State transition |
|---|---|
| Clean power cut | The selected operation is either not applied or applied completely. The device then rejects flash operations until reopened. Flash contents and persistent fault markers survive reopening. |
| Torn program | The first choice selects how many program units before the interrupted unit complete; the bound is the number of units in the request, so at least one unit remains interrupted. Each eligible `1` to `0` transition in that unit then chooses old (`0`), programmed (`1`), or unstable (`2`) state. Choices are made in increasing byte order and least-significant-bit-first order. Later units remain unchanged. |
| Torn erase | Every bit in the selected sector chooses erased (`0`), unchanged (`1`), or unstable (`2`) state in increasing byte order and least-significant-bit-first order. The sector is marked weak until a later complete erase. |
| Weak sector | Programming a weak sector selects unchanged (`0`), programmed (`1`), or unstable (`2`) for each eligible `1` to `0` transition, in byte and least-significant-bit order. A program that touches a weak sector with eligible transitions requires an explicit choice driver. A complete erase clears the weak marker and all unstable-bit markers for that sector. |
| Program over an unstable bit | A later program does not settle an unstable bit: the bit keeps its unstable marker, and each read still chooses its value, until a complete erase of its sector. The Infineon NOR FAQ treats an interrupted area as requiring an erase before reuse. |
| Unstable read | In the default per-bit mode, each read of an unstable bit makes a fresh `choice_pick(..., 2, ...)` call for its observed value: `0` reads as zero and `1` reads as one. Choices are made in increasing byte order and least-significant-bit-first order. Repeating the same read can therefore return a different byte. This abstraction applies only to bits marked by an interrupted operation; the stored flash byte is unchanged. |
| Recovery interruption | The clean-cut transition can be selected during recovery operations. The next reopen preserves the flash and fault markers and permits recovery to run again. |

Torn faults target a future one-based operation index and a matching operation type. A mismatched operation at the selected index is rejected without advancing the index. A valid torn program or erase that finishes its choice sequence updates the operation count and simulated time, increments an erase counter for erase, applies the partial state, and returns a power-cut status. A choice sequence that runs out is rejected before changing flash state or counters.

An invalid address, length, or alignment does not change flash state. A rejected operation does not count as a started physical operation. A started erase increments its sector erase counter even if the erase is interrupted, because erase activity has begun. Reads, programs, and erases count as operations only after their arguments pass validation.

## Resolution at first read

`fsim_device_resolve_at_first_read` switches a device, before its first operation, to a second mode that the lazy discovery driver uses. The mode changes the torn program and the unstable reads. The other faults keep the rules above.

| Event | State transition in this mode |
|---|---|
| Torn program | The completed units are written as above. Each eligible `1` to `0` transition of the interrupted unit keeps its stored `1` and becomes deferred, unless its byte is in a weak sector; a weak-sector byte draws per bit as above. |
| First access to a deferred byte | A read, a program or a torn erase that covers the byte first draws one state from the attached driver: unchanged (`0`) leaves the bits at `1`, programmed (`1`) clears them to `0`, and unstable (`2`) marks them unstable. The bits stop being deferred. |
| Read of an unstable byte | Each read draws one value, `0` or `1`, shared by all unstable bits of the byte. A value that differs from the byte's last value is a value change. Once the device has `max_value_changes` value changes, a byte with a last value keeps that value without a draw. A byte read for the first time draws. |
| Complete erase | Clears the deferred bits and the last values of the sector without a draw. |
| Torn erase | Resolves the deferred bytes of the sector first, then draws per bit as above. A completed torn erase clears the last values of the sector. |

A byte's state draw comes before its value draw, and bytes are handled in increasing address order. A request that fails on a draw leaves the stored bytes, the masks, the last values and the value-change count unchanged. The deferred bits of a generic NOR byte are the bits that are one before the program and zero in its requested value, so the target of a deferred byte is its stored value with the deferred bits cleared; the state digest does not store it separately.

Limits: a byte with mixed patterns is not reached; with `max_value_changes` 0, each unstable byte keeps the value of its first read for the whole run; and `fsim_device_save_image` refuses the device, because the image format does not hold the deferred bits.

## Excluded effects

Version 1 does not model brownout voltage curves, chip-specific timing phases, MLC retroactive corruption outside the interrupted region, retention aging, read-disturb accumulation, ECC failures, wear-out thresholds, or an empirically derived probability distribution. The related NAND measurements are evidence for fault classes, not parameters for these excluded effects.
