# silpack

A lossless compressor for the Silesia corpus, written from scratch in C++20 with no
dependencies. One binary compresses any file, but only the size of the corpus files
matters for design decisions.

`xml` has a model of its own, which takes it from 5,345,280 to 214,369 bytes. Every other
file goes through the shared core alone.

## Build and run

```
cmake -S . -B build && cmake --build build -j
ctest --test-dir build -j --output-on-failure

build/silpack c ../xml xml.xpk      # compress
build/silpack d xml.xpk xml.out     # decompress
```

`xml` takes about two minutes and 8 GB of memory in each direction.

## How it works

Every bit of the input is predicted from the bits before it, and the prediction drives a
binary arithmetic coder. The decompressor makes the same predictions, so it can undo the
coding. The compressed file starts with a few bytes for the original size and the kind of
file. The coded bits follow.

The code has two halves. `src/core/` works for every file and does not depend on the other
half. `src/files/` has one folder, and one namespace, for each corpus file that gets special
treatment.

### The core

| Path in `src/core/` | Role |
|---|---|
| `codec` | `compress()` and `decompress()` |
| `coding/` | The arithmetic coder, and the `Predictor` interface it relies on |
| `input/` | What is known about the input so far: `History` for any file, `WordState` for text, `TarState` for tars. Also splits tars into files |
| `contexts/` | The contexts, which decide what counts as "the same situation" |
| `model/` | Learns from the contexts, and blends their predictions |
| `file_format.h`, `file_model.h` | The interfaces that a file-specific half implements |

A context boils everything known about the input down to one number. Positions with the same
number share statistics. Every file gets the contexts in `shared_contexts`. Those in
`text_contexts` and `tar_contexts` are there for the file models that want them.

`BlendedPredictor` runs these steps for each bit:

1. Each context's `ContextPredictor` looks up what followed the same context before. Each
   `MatchModel` finds the last place where the same bytes occurred, and expects the same
   to follow.
2. A layer of `Mixer`s blends all of that. Each has many sets of weights, and picks one by
   a different `Aspect` of the situation, such as the last byte or the column.
3. A second layer blends the results of the first, and is averaged.
4. Four `Refiner`s correct the outcome from past experience, and a last mixer weighs their
   opinions.

### Adding a file

1. Make a folder `src/files/<name>/` with the namespace `silpack::<name>`.
2. Derive from `FileFormat`: recognize the file, and rearrange it if that helps.
3. Derive from `FileModel`: add contexts and mixer aspects. Everything has a default, so
   this can start empty.
4. Add the format to the end of the list in `src/files/all_formats.cpp`.

### `xml`

`xml` is a tar of 21 XML files. `XmlFormat` puts them in a different order: the W3C
specifications, then the plays, then the rest. `XmlModel` adds contexts for tags, values
and words, and knows some particular files:

- **`tpc.xml`** is sample data from the TPC database benchmark. Its random-looking text came
  from a simple random number generator. `TpcData` runs the same generator from the same
  seeds, so the contents are known in advance and the file costs about 1 KB.
- **`stats1.xml` and `stats2.xml`** are baseball statistics. `PlayerRecord` works out earned
  runs from the ERA and innings, and relates the other numbers to each other. The second
  file repeats most of the first.

## Reproducibility

The decompressor must compute exactly the same floating-point numbers as the compressor.
The build turns off automatic fused multiply-add, and `Mixer` spells out its own. `log` and
`exp` come from the system's math library, so use the same build for both directions.

## Explainer

`docs/architecture.html` shows the whole design, with what each part predicted at real
positions in `xml`.
