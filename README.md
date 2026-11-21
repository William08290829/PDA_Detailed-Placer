# PDA HW3 — Detailed Placer

Homework 3 for CS6135 VLSI Physical Design Automation: a detailed placer that reduces the total wirelength of a legalized placement.

## Problem

The input is a legalized placement of standard cells (movable) and macros (fixed), along with its netlist. The placer moves only the movable cells:

- Fixed modules must keep their positions.
- The result must stay legal. No modules may overlap, and the lower-left corner of every movable cell must align with a row and a site.
- Each cell's orientation must match the orientation of the row it is placed on.

The objective is to **minimize the total HPWL** (half-perimeter wirelength, in DBU) over all nets in the `NETS` section. Special nets are excluded. To simplify the calculation, every pin of a module is treated as located at the module's lower-left corner.

## Input / Output Format

**Input** (`testcase/*.lef`, `testcase/*.def`)

- **LEF** gives the library information: unit conversion (`DATABASE MICRONS 2000`), the site definition (`CoreSite`, 0.1 µm × 1.2 µm), and the size of every standard cell (`CLASS CORE`) and macro block (`CLASS BLOCK`). Dimensions are in microns.
- **DEF** gives the design information: `DIEAREA`, placement `ROW`s, `COMPONENTS` (each module's position, orientation and `PLACED`/`FIXED` status), I/O `PINS`, and `NETS`. Coordinates are in database units.

```text
ROW CORE_ROW_0 CoreSite 6000 6000 FS DO 8668 BY 1 STEP 200 0 ;
COMPONENTS 72094 ;
  - inst0 SDFFHQX2 + PLACED ( 1378200 627600 ) N ;
  - inst13083 MEM2 + FIXED ( 881872 326792 ) N ;
...
NETS 72410 ;
  - net2110 ( PIN pin998 ) ( inst46290 Q ) ( inst11143 Q ) ... ;
```

**Output** (`output/*.def`): a DEF file in which only the coordinates and orientations in the `COMPONENTS` section are updated. Everything else must be exactly the same as the input DEF.

> **Note:** `testcase/public4.def` and `output/public4.def` (~135 MB each) are not included in this repository because they exceed GitHub's 100 MB file-size limit. `public4.lef` and all public1–3 files are included. To run public4, put `public4.def` from the course package into `testcase/`, then generate `output/public4.def` with `./bin/hw3`.

## Algorithm

1. **Parsing & preprocessing.** The placer parses LEF and DEF and converts units to DBU. It then splits each row into **row segments** at fixed macros and builds a free-site list and a bin index for each segment.
2. **Iterative optimization.** Each pass runs the following steps in this order (`GLIC`) until it reaches 10 passes or the time budget runs out:
   - **G — Global Swap / Vertical Swap.** For each cell, compute its *optimal region* (the median interval of the bounding boxes of its connected nets). Then try to move the cell to an empty slot, or swap it with another cell, inside that region. The cell takes the first move that improves HPWL.
   - **L — Local Reordering.** Slide a window of 3 adjacent cells along each segment and try every permutation.
   - **I — Independent Set Matching (ISM).** Group same-width cells that share no nets, and add nearby empty slots as extra candidate positions. Then solve the best assignment as a linear assignment problem (LAP) with the Hungarian algorithm.
   - **C — Single-Segment Clustering.** Keep the cell order within each segment and move each cell toward its median-optimal x. When cells would cross, merge them into clusters (Abacus-like). A segment's result is kept only if the real HPWL improves.
3. **Time control.** A `Timer` limits the runtime. The optimization deadline is `0.95 × limit − 0.3 × parse time`, which leaves time to write the output DEF.

## Build and Run

Requires `g++` (C++11) and `make` on Linux.

```bash
# Build; the executable is placed at bin/hw3
cd src
make            # Release build (-O3)
make DEBUG=1    # Debug build (-O0 -g, with AddressSanitizer / UBSan)
make clean      # Remove build artifacts
cd ..

# Run: ./bin/hw3 [-t <time limit sec>] <input LEF> <input DEF> <output DEF>
./bin/hw3 testcase/public1.lef testcase/public1.def output/public1.def

# Run all public cases with a 70-second limit (default limit is 300 s)
for i in 1 2 3 4; do ./bin/hw3 -t 70 testcase/public$i.lef testcase/public$i.def output/public$i.def; done
```

## Verification

Use the TA-provided verifier to check that an output is legal and to report its HPWL:

```bash
chmod +x verifier/verify   # if you get "Permission denied"
./verifier/verify testcase/public1.lef testcase/public1.def output/public1.def
```

A legal output prints `[Success] Your output file satisfies our basic requirements.`

## Results

All runs used `-t 70`.

| Case    | Components | Nets    | Initial HPWL   | Final HPWL     | Reduction | Baseline       | Runtime |
|---------|------------|---------|----------------|----------------|-----------|----------------|---------|
| public1 | 8879       | 3153    | 84,734,800     | 81,797,000     | 3.47%     | 83,036,000     | 2.4 s   |
| public2 | 72094      | 72410   | 3,650,045,214  | 3,605,732,754  | 1.21%     | 3,625,878,314  | 8.0 s   |
| public3 | 539611     | 537577  | 31,414,769,840 | 30,190,697,900 | 3.90%     | 31,265,938,140 | 66.4 s  |
| public4 | 899404     | 895253  | 42,085,759,815 | 41,549,218,735 | 1.27%     | 41,714,599,410 | 66.7 s  |

Runtimes were measured on a shared Linux workstation and will vary with machine load. public3 and public4 stop when the time budget runs out, so their results improve when the machine has more free time.

## Project Structure

```text
├── bin/hw3                  # Executable
├── src/
│   ├── main.cpp
│   ├── Makefile
│   ├── README
│   ├── Parser/              # LEF/DEF parsing and command-line arguments
│   ├── Placer/              # Row segments (SingleRowDP) and optimization (GlobalSwap: GS/VS, LR, ISM, clustering)
│   ├── OutputWriter/        # DEF output (updates COMPONENTS only)
│   ├── Structure/           # Macro / Component / Row / Net / PlacementDB data structures
│   └── Timer/               # Timing utilities
├── testcase/                # Public test cases (public4.def not included, see note above)
├── output/                  # Placement results (public4.def not included)
├── verifier/                # TA-provided checker
└── CS6135_HW3_spec.pdf      # Assignment specification
```
