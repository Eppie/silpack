# xmlpack

A lossless compressor for the `xml` file of the Silesia corpus, written from scratch in
C++20 with no dependencies. It compresses the file from 5,345,280 to 214,399 bytes. It
round-trips any input, but only `xml` matters for design decisions.

## Build and run

```
cmake -S . -B build && cmake --build build -j
ctest --test-dir build -j --output-on-failure

build/xmlpack c ../xml xml.xpk      # compress
build/xmlpack d xml.xpk xml.out     # decompress
```

Each direction takes about two minutes and 8 GB of memory.

## How it works

Every bit of the input is predicted from the bits before it, and the prediction drives a
binary arithmetic coder. The decompressor makes the same predictions, so it can undo the
coding. The compressed file is the original size (4 bytes) followed by the coded bits.

`xml` is a tar of 21 XML files. They are first put in a different order: the W3C
specifications, then the plays, then the rest.

| Path in `src/` | Role |
|---|---|
| `main.cpp` | Command line and file I/O |
| `codec` | `compress()` and `decompress()` |
| `arithmetic_coder` | Turns bits and probabilities into bytes, and back |
| `tar`, `transforms` | Splits the tar into files, and reorders them |
| `predictor.h` | `Predictor` interface, and `makePredictor()`, which picks the one in use |
| `document/` | `Document`: everything known about the input so far |
| `contexts/` | The contexts: what counts as "the same situation" |
| `model/` | Learns from the contexts, and blends their predictions |

### Document

`Document` takes in each byte once and passes it to several trackers: `XmlState` (open
elements, tags, values), `WordState` (words and text without tags), `ValueHistory`,
`Followers`, and three for particular files, described below.

### Contexts

A context is a function that boils the `Document` down to one number. Positions with the
same number share statistics. There are about 90, in five groups: the last 1 to 20 bytes,
other byte patterns, XML structure, words, and particular files.

To add one, add an entry to the list in the right file in `contexts/`.

### Model

`BlendedPredictor` runs these steps for each bit:

1. Each context's `ContextPredictor` looks up what followed the same context before. Each
   `MatchModel` finds the last place where the same bytes occurred, and expects the same
   to follow.
2. Fourteen `Mixer`s blend all of that. Each has many sets of weights, and picks one by a
   different clue, such as the kind of file, the open element, or the last byte.
3. Four more mixers blend those fourteen results, and are averaged.
4. Four `Refiner`s correct the outcome from past experience, and a last mixer weighs
   their opinions.

### Knowledge about particular files

- **`tpc.xml`** is sample data from the TPC database benchmark. Its random-looking text came
  from a simple random number generator. `TpcData` runs the same generator from the same
  seeds, so the contents are known in advance and the file costs about 1 KB.
- **`stats1.xml` and `stats2.xml`** are baseball statistics. `PlayerRecord` works out earned
  runs from the ERA and innings, and relates the other numbers to each other. The second
  file repeats most of the first.
- **The tar format** determines the padding and the header checksums (`TarState`).

## Reproducibility

The decompressor must compute exactly the same floating-point numbers as the compressor.
The build turns off automatic fused multiply-add, and `Mixer` spells out its own. `log` and
`exp` come from the system's math library, so use the same build for both directions.

## Explainer

`docs/contexts.html` shows, at real positions in `xml`, how contexts are blended. It covers
a smaller model with nineteen contexts and one mixer.
