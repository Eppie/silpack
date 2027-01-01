# silpack

A lossless compressor for the Silesia corpus, written from scratch in C++20 with no
dependencies. Each corpus file has its own archive. Both directions start with the
same built-in rules and learn as they go. No external model, dictionary or other corpus
file is needed to decode an archive. The source is available under the
[MIT License](LICENSE).

**[How silpack works](https://eppie.github.io/silpack/)** describes the v0.2.0
models with interactive examples. The sections below describe the current code.
The [terminology guide](TERMINOLOGY.md) maps earlier names to the current source.

## Silesia results

The December 2026 experiments brought the total to **18,972,095 bytes**, saving
**536,580 bytes** across the twelve archives. [Experimental results](EXPERIMENTS.md)
gives the exact sizes, round-trip times and evidence behind each change, including
experiments we set aside. The measurements used one Apple silicon Mac, with a limit of
ten minutes per file in each direction. They cover the individual builds used during
development. Keep the corresponding revision with each archive for decoding.

### Release v0.2.0

The 12 release archives totaled **19,508,675 bytes**. The models are tuned to this corpus. In particular, the
76-byte `osdb` archive stores the generator states and address lengths needed to reconstruct the
synthetic table. The XML model reproduces the generator used for `tpc.xml`, and the NCI model
calculates the hash in each record from the molecule.

| File | Original bytes | Compressed bytes | Ratio | Compress | Decompress |
|---|---:|---:|---:|---:|---:|
| `dickens` | 10,192,446 | 1,777,562 | 17.44% | 2:58 | 3:24 |
| `mozilla` | 51,220,480 | 3,919,142 | 7.65% | 5:54 | 5:46 |
| `mr` | 9,970,564 | 1,175,471 | 11.79% | 2:27 | 2:23 |
| `nci` | 33,553,445 | 143,639 | 0.43% | 0:19 | 0:19 |
| `ooffice` | 6,152,192 | 1,009,996 | 16.42% | 1:58 | 1:57 |
| `osdb` | 10,085,684 | 76 | 0.00% | 0:00 | 0:00 |
| `reymont` | 6,627,202 | 515,515 | 7.78% | 1:49 | 1:48 |
| `samba` | 21,606,400 | 1,445,737 | 6.69% | 4:35 | 4:01 |
| `sao` | 7,251,944 | 1,806,567 | 24.91% | 0:08 | 0:08 |
| `webster` | 41,458,703 | 4,110,151 | 9.91% | 4:44 | 4:43 |
| `x-ray` | 8,474,240 | 3,394,300 | 40.05% | 1:18 | 1:19 |
| `xml` | 5,345,280 | 210,519 | 3.94% | 1:33 | 1:33 |
| **Total** | **211,938,580** | **19,508,675** | **9.20%** | **27:44** | **27:21** |

Times are in minutes and seconds, for one file at a time on one fast multi-core computer, and
include reading and writing the files. Every file comes back byte for byte. The release archives were
the same on ARM and x86 processors. The time depends on the number of cores, their speed and, for
`webster` above all, the speed of the memory.

Each corpus file has code of its own. Any other file goes through the shared core alone, or
through the code for the corpus file that it resembles.

## Build and run

Use CMake 3.20 or newer and a C++20 compiler with thread support. The commands
below assume a single-configuration build with Clang or GCC and a Unix shell.
For the benchmark, download the
[Silesia corpus](https://mattmahoney.net/dc/silesia.html) separately and put
the 12 input files in the parent directory of the source tree.

```
cmake -S . -B build && cmake --build build -j
build/silpack_tests --fast                 # component checks
ctest --test-dir build -R ^edge_cases$ --output-on-failure  # also round-trip small fixtures

build/silpack c ../xml xml.xpk      # compress
build/silpack d xml.xpk xml.out     # decompress
build/silpack -v c ../xml xml.xpk   # show progress, speed and the time left
```

On x86, the program is built for the computer that compiles it and uses AVX2 or AVX-512
where available. Configure with `-DSILPACK_NATIVE=OFF` for a program that has to run on
other computers. The experimental models have only been checked on Apple silicon.

On Apple silicon, configure with `-DSILPACK_SME=ON` to enable the optional Arm SME
code for batches of dense predictions and recurrent training. It requires Apple
Clang 17 or newer with the SME header and compatible hardware. It falls back to
the regular code when the required features are unavailable. The default is off.

On Apple silicon, `cmake --build build --target silpack_compact` also produces
`build/compact/silpack` for local use. This optional target uses Python 3 and
the Mac developer tools. It limits exports, removes unused symbols and applies
an ad hoc signature. It checks the code, data, addresses, retained symbols and
loader fixups against the normal build before publishing the smaller file.
Keep `build/silpack` for debugging. The compact executable has its own UUID.

For a smaller standalone CLI on Apple silicon with Apple Clang, build the optional
`silpack_small` target. The following commands use a Release build with
SME enabled.

```
cmake -S . -B build -DSILPACK_SME=ON
cmake --build build --target silpack_small -j
python3 tests/check_cli.py build/small/silpack
```

Use **`build/small/silpack` only on trusted inputs**. It trades debugging and
hardening features for size. It disables C++ exceptions, stack protectors and
unwind tables, and allows the linker to place constant pointers in writable
data. A fatal codec error reports a message and exits immediately, even on a
worker thread. An ordinary format mismatch can still select the generic codec.
The normal CLI, library and tests retain their usual error handling.

The [small build](cmake/small/CMakeLists.txt) uses full link-time optimization.
Most files use `-Oz`, with higher optimization levels on frequently executed
model and arithmetic code. The final executable is stripped, signed locally and
checked with `codesign --verify --strict`. Its length depends on the compiler,
SDK, build type and processor options. The CLI test checks error exits, output
limits, format selection and round trips without requiring the corpus.

The decoder defaults to a 1 GiB limit on the declared output and individual
decoded streams. Some formats also apply it to expanded contents or metadata.
Pass a byte count as the last argument to change it for one archive.

```
build/silpack d xml.xpk xml.out 2147483648  # allow up to 2 GiB
```

Models and parallel workers use additional memory. Checks on headers,
lengths and stream endings catch many malformed archives. The format has
no checksum, so these checks cannot detect every change to the data.

The CLI and benchmark report time spent in the codec. The experimental table
times the whole command, including reading and writing files. Some of the later
measurements used SME. To measure both directions in memory and check the result
without creating archives, pass one or more inputs to the test binary.

```
build/silpack_tests ../xml ../nci
```

To compress and decompress the corpus one file at a time, run `./benchmark.sh`. It shows the
size and both times of each file, and checks that the file comes back unchanged. It looks for
the corpus in the parent directory or in `~/silesia`.
Use `-c` for another directory, `-b` for another program, `-o` to keep the archives, and name
files to run only those.

To measure the total for this build and check each decoded file against the original, run

```
build/silpack_tests ../dickens ../mozilla ../mr ../nci ../ooffice ../osdb \
  ../reymont ../samba ../sao ../webster ../x-ray ../xml
```

You can also run the 12 round trips with `ctest --test-dir build -L corpus --output-on-failure`.
For a refactor, keep a known-good `.xpk` from the same model version next to each input
and run the stricter comparison instead. It checks both the encoded archive and the decoded contents
byte for byte, reports the compressed total, and leaves the reference files untouched.

```
build/silpack_tests --verify ../osdb ../sao   # selected inputs
cmake --build build --target verify_archives  # complete corpus
```

CMake looks for corpus files in the parent directory by default. Set
`-DCORPUS_DIR=/path/to/silesia` at configure time to use another directory.

Most files keep four or more cores busy. `osdb` and `sao` need only one. The number of cores
changes how long a file takes, but not the archive. The larger models use several gigabytes
of memory per file. The release used up to 35.2 GB for `webster` with nine workers.
The current model codes six sections in parallel on this input. Each worker can
also use helper threads. During the timed Webster run, samples roughly five seconds
apart showed up to 45.02 GiB resident during compression and 44.95 GiB during decompression.
The true peaks could be higher.
Run the corpus tests one at a time on a machine with enough memory.

With one archive per input in the corpus directory, this Bash or Zsh command
counts the compressed bytes without running the codec.

```
wc -c ../{dickens,mozilla,mr,nci,ooffice,osdb,reymont,samba,sao,webster,x-ray,xml}.xpk
```

Each archive decodes independently. Keep the matching executable or source revision with
archived results. Changes to the prediction models can change the bitstream, and the file
header does not identify the model revision.

## How it works

The compressor rewrites some files into streams of symbols. A binary arithmetic
coder encodes the streams one bit at a time using probabilities that the decoder
can reproduce from information it already has. A short header gives the
original size and file type. The coded bits follow.

The code has two halves. `src/core/` works for every file and does not depend on the other
half. `src/files/` has one folder, and one namespace, for each corpus file that gets special
treatment.

### The core

| Path in `src/core/` | Role |
|---|---|
| `codec` | File recognition, archive headers and dispatch through `FileFormat` |
| `coding/` | Arithmetic coding and byte streams with optional training examples |
| `input/` | What is known about the input so far: `History` for any file, `WordState` for text, `TarState` for tars. Also splits tars into files |
| `contexts/` | The contexts, which decide what counts as "the same situation" |
| `model/` | Learns from the contexts, and blends their predictions. Most of the time goes here |
| `symbols/` | An alternative to predicting bytes: codes small numbers, each with contexts chosen by the caller |
| `file_model.h` | Per-stream model extensions and the factory that builds one from the predictor’s history |
| `text/` | Code, markup and PDF text state shared by Mozilla and Samba |
| `deflate/` | Raw DEFLATE blocks and match finding shared by the ZIP, PNG and zlib readers |
| `gif/` | GIF frames, data blocks and LZW shared by Mozilla and Samba |
| `x86/` | Instruction decoding |
| `team` | The few threads that share a step of a model, which takes microseconds |
| `parallel` | Threads for larger work: worker pools, independent loops, cooperating tasks and producer/consumer tasks |
| `assistant` | A thread that does a job while its owner goes on |
| `memory` | Aligned arrays, and large pages for large tables |
| `array`, `map.h`, `sort.h` | Shared storage, hash tables and sorting |
| `callback.h` | Owning callbacks and borrowed function references |
| `fail.h` | Typed exceptions or immediate CLI failure, according to the build |
| `progress` | Counts finished work, for the display of `-v` |
| `bytes.h`, `little_endian.h` | Borrowed byte and text views, and unsigned fields up to eight bytes wide |
| `hash.h`, `lcg32.h` | Context hashes and the deterministic generator step for initialization and replay |
| `model/adagrad.h` | A scalar AdaGrad update shared by five formats |
| `text/sparse_bit_correction.h` | Sparse log-odds adjustments for Dickens and Webster |

A context summarizes part of the history as a number. Positions with the same
number share statistics. Every `ContextMixingPredictor` includes the contexts in
`shared_contexts`. A format can also use `plain_text_contexts`, `structured_text_contexts`
or `tar_contexts`.

For each bit, the predictor runs five steps.

1. Each `ContextPredictor` looks up the outcomes of earlier bits with that context.
   Each `MatchModel` searches for an earlier occurrence of the current byte suffix
   and predicts what came next.
2. The first layer of logistic mixers combines the predictions. `stretch(p)` converts
   a probability to log-odds. Each `MixerContext`, such as the last byte or the column,
   selects a set of weights for its mixer.
3. The second layer mixes these results. The predictor averages its outputs in log-odds.
4. Four adaptive probability maps (APMs) perform secondary symbol estimation (SSE).
   A file model may supply more APM contexts. Each `AdaptiveProbabilityMap` interpolates
   between two of 33 entries in the selected curve. A final mixer weighs the original
   estimate and the mapped predictions. `squash(x)` returns a probability.
5. `ForecastCalibration` can make a further correction using the probability mass left
   after reading part of a byte. A forecast may lose much of its value as soon as the
   prefix rules out its favorite word.

Several models train the first layer on a mix of its own errors and those of the
second layer. They can also reduce the learning rate when many inputs are strong.
Both encoder and decoder update their weights after seeing the same bit.

File models can also give a probability for every possible next byte. The mixer sees how
much probability each side of a bit has among the bytes still possible. `GruPredictor`
learns these forecasts with gated recurrent units. For Reymont, `TextForecast` gives the
network the current word, the previous word and information about the surrounding text.
Both directions start with the same parameters and train on the symbols as they go. At the
end of each training window, the network goes back through its steps to find out how the
weights should change. The recurrent gradients accumulate in reverse step order.
The regular code groups up to eight steps at a time to reduce memory traffic. The
optional SME code can group up to 128 steps when the hidden width is a multiple of
32 and at least 16 steps are ready. The change takes effect one window later,
so another thread can work it out in the meantime.
`ReplayNetwork` revisits short passages of the decoded prefix between training windows.
It keeps separate state for those passages and shares the learned weights.

The models in `symbols/` predict one symbol at a time, bit by bit. `SymbolModel` blends a few
contexts. `FieldModel` and `ContextMixingSymbolModel` also take guesses at the symbol, and forecasts
with a probability for each of its values:

- **`PrefixProbabilityTree`** (`model/prefix_probability_tree.h`) adds up a forecast once per symbol, for every
  prefix of its bits. The chance of the next bit then follows from two of these sums.
- **`LogOddsCorrection`** (`model/log_odds_correction.h`) learns a log-odds offset. Each
  clue about the symbol has a say after every prefix. All of them are trained together, so a
  clue that tells nothing new receives little weight.
- **`ValueHistory`** compares a forecast with the values that followed the same clues before.
- **`CandidateScorer`** judges a list of values by the features of each.

Each group of 16 clues and each feature has a table of its own, so several threads can look
them up and train them at the same time.

### Adding a file

1. Create `src/files/<name>/<name>_format.cpp` in namespace `silpack::<name>`. Add its
   source to `silpack_files` in CMake.
2. Implement `tryEncode` and `decode` as private functions in that file. Reject unrelated
   inputs by returning `false` before writing any bits. Otherwise use the parsed input
   to encode the payload, then return `true`. Define `const FileFormat kFormat{tryEncode, decode};`
   outside the anonymous namespace.
3. Declare the entry in `src/files/all_formats.h` and append it to the array in
   `src/files/all_formats.cpp`. The first matching entry wins. Its one-based position is
   the archive ID. Zero selects the generic format.
4. Add a small round-trip fixture in `tests/` and register the corpus input in CMake.

For byte streams, pass the same model factory and optional example to `encodeBytes`
and `decodeBytes`. The predictor creates a new `FileModel` for each stream, then learns
the example before processing the first bit. The example must be available to both
sides. See `xml_format.cpp` for a reversible byte transform.

For structured data, use `SymbolCoder` so both directions visit fields in the same order.
A format can combine these approaches. Samba, for example, codes its tables as symbols
and uses a separate byte predictor for text. Keep common algorithms in `src/core/` and
choose format-specific options at the call site. Check lengths before allocating
storage. Use `NumberModel::codeBounded` for counts with an upper bound, and
call `finish()` on every nested arithmetic stream after its final symbol.

For independent jobs use `parallelFor` and store results by index. For repeated
batches reuse a `WorkerPool`. The calling thread takes part, and between batches the others
watch for the next one for a while before they sleep. Limits apply to each loop
individually. Use `runTogether` for tasks that need to synchronize at barriers: each gets a
thread of its own, and must release its peers on failure. Use `startTask` for work that
overlaps its caller, and `pipeline` when the consumer can process one result while the
producer works on the next.

Within a model, `myTeam().run` splits a step that takes only a few microseconds, such as
updating the contexts of a `ContextMixingPredictor`. Give it an estimate of the time that one
thread needs: a share has to be worth 400 nanoseconds, so small steps are not split. Every
thread that calls this has a `Team` of its own, with up to four threads including itself. The
fast cores that no thread is busy on are divided among the teams, so each gets more help as
others finish. The helpers watch for the next step, and go to sleep when none comes for a
while. The result must not depend on the number of shares, or other computers could not decode
the archive.

It pays to give a thread the data that it used last, which is still in its cache. So each thread of
a `ContextMixingPredictor` trains the mixers that it is going to use for the next bit, and asks for their
new weights as soon as it knows that bit. The threads of a `GruPredictor` divide the weights
of an output in the same way when they train them and when they make a forecast.

A `GruPredictor` leaves it to an `Assistant` to work out how the weights should change, unless
its own thread can do that within a few microseconds. Either way, the change takes effect one
training window later, however long the work takes, so this does not depend on the computer either.
When a model has several networks that do not depend on each other, `Assistant::together` runs
them at the same time if there are processors to spare.

### `xml`

`xml` is a tar of 21 XML files. `xml_format.cpp` puts the W3C specifications first,
then the plays, then the rest. `XmlModel` adds contexts for tags, values and words.
`XmlValueHistory` tracks the two most recent values of each field.

- **Specifications and plays** share a spelling model. `ReplayNetwork` revisits earlier
  passages and uses the surrounding element and previous word as clues to the next
  character. `WordPrefixPredictor` learns which letters can follow each prefix given the current
  XML element and the stems and endings of recent words. In the plays, earlier
  lines from the same speaker also help predict how a word continues.
  The correction distinguishes names, attributes and positions in prose.
- **`tpc.xml`** is sample data from the TPC database benchmark. `TpcData` reproduces
  its multiplicative linear congruential generator using a separate seed for each
  column. A small list of label spellings is enough to reconstruct the orders and
  their line items when the generated data match exactly.
- **`stats1.xml` and `stats2.xml`** are baseball statistics. `PlayerRecord` works out earned
  runs from the ERA and innings, and relates the other numbers to each other. The second
  file repeats most of the first. Matching player records can be regenerated from
  the first document, using the second document's field order. Shorter end tags in
  the first file and self-closing tags in the typed assembly files reduce the number
  of bytes the model processes. Each substitution is checked for an exact inverse.

### `dickens`

`dickens` contains 14 plain texts by Charles Dickens from Project Gutenberg,
including novels, stories, a travel book and a history of England.
`dickens_format.cpp` rewrites the text before the core sees it.

- **`line_wrap`** joins the lines of each paragraph. `WrapCoder` codes where the line breaks
  were, and nearly all of them follow from the width of the lines.
- **`book_style`** uses four bits per book to undo changes to quotation marks,
  dash styles and spacing. Apostrophes inside words stay in place.
- **`word_codes`** writes each word as its class and then which word of the class it is.
  `clusterWordsByExchange()` groups words by their neighbors and the punctuation
  between phrases. It moves words between classes to improve the fit to adjacent
  pairs of classes.
  It accounts for the cost of scoring every word in a class on each occurrence.
  Classes with similar predecessors get codes with common binary prefixes.
  The 58 most common words have a code of their own.
  Words seen twice have their own class. Words used only once share a code followed
  by their spelling and never enter the list of candidates for later words.
  A single initial capital becomes a mark before the word. “I” and words
  with additional capitals keep their original spelling.

`EnglishModel` adds contexts for the latest words and their classes, sentences and
quotations. `WordForecast` predicts which member of a word class to expect and what comes
between words. Two networks use different word descriptions and review earlier passages.
The model learns how much to trust each remaining forecast as the bits of a byte arrive.
`WordCache` learns which words tend to occur near each other and which ones are names.
At the start of a word, `ValueHistory` uses recent words, their classes and quotation
marks to adjust the probability of each class. `ByteNetwork` learns directly from the
rewritten text, including every space.
`DialogueCorrection` tracks the kind of paragraph, whether a quotation is
open and how recently it ended. It learns how those cues affect the next
bit in a spelling, at a word boundary or in a reporting clause.

### `mozilla`

`mozilla` is a tar archive of the Mozilla browser for Tru64 UNIX on the Alpha processor.
It contains programs, libraries, ZIP archives, pictures and text. `mozilla_format.cpp`
unpacks the tar and its ZIP members into a `MozillaPackage` and codes each kind of
content in a separate stream.

- **`AlphaInstructionCoder`** codes machine instructions field by field. It keeps track
  of registers, jump targets and which function or variable an address stands for.
  Recurrent predictions use the preceding operations, register uses and offsets.
  The models learn from a single instruction stream across all programs and libraries.
  For a memory access, the model predicts the base register first. It tracks which
  instructions supplied each register's value and where the code used it afterward.
  Each function starts with fresh records for incoming argument registers,
  pending results and values saved to the stack. These help predict operations,
  register choices and branches before and after a call.
  The six-bit Alpha opcode can share a token with other fields of a common instruction.
  `FieldCompatibilityModel` scores candidate registers and offsets against the
  instruction being coded. Recent fields help correct the forecast as each bit
  becomes known. `InstructionGuide` uses similar procedures to predict registers
  and offsets, adjusting for differences in register allocation and stack layout.
  A second match handles changes in the order of up to six operations. The model
  learns how much to trust each match from agreement between the guesses and
  their accuracy on earlier fields. `branches.cpp` tracks call targets and branch labels.
  `GotReferenceModel` learns which entries in the global offset table (GOT)
  an instruction can refer to.
- **`ObjectCoder`** codes the tables of a program or library. `EcoffLayout` locates
  the sections of the Alpha ECOFF file. `EcoffRecordCoder` uses earlier libraries
  to predict headers and small tables. `DynamicSymbolTableCoder` handles the dynamic
  symbols and `GotCoder` codes the contents of the GOT. Hash tables follow from
  the names and the relocations. In 122 of the 134 programs and libraries, the
  linker sorted the relocations with an old, unstable quicksort. `findLinkOrder()`
  searches for the order they had before, which is much easier to predict.
  Sorting again restores the file. For 94 of them it finds the exact order.
  The others need corrections, which are stored. For difficult tables the encoder
  uses the sections that pointers refer to and fits the first two levels of the
  sort before comparing the complete order.
- **Stack restoration records** describe the space each function reserved on entry
  and where it saved registers. The procedure table locates the opening instructions.
  Their operands usually give the record contents, so only differences need coding.
- **`BinaryModel`** looks at the same byte position in successive 2-, 4-, 8- and
  16-byte array elements. It combines these patterns with a small recurrent network
  for constants and data. During decoding, pointer reconstruction can run as soon
  as the constants are available. Earlier class records help predict the
  addresses of related type records, virtual tables and destructors.
- **Glyph metrics** with integer advance widths and bounding boxes can use the
  same layout as the compact glyph tables. Every packed run has to expand
  to the exact floating-point bytes of the original.
- **`InterfaceCoder`** codes type libraries, which tell scripts what methods the
  components have. `readTypeLibrary()` drops all positions, since they follow from
  the rest. `InterfaceIdCoder` finds most of the random-looking interface IDs
  among the constants of the programs.
- **`PalettePixelCoder`** codes the palette indices of GIF frames. `packGif()`
  repeats the choices of the original LZW encoder so the same bytes come out.
  In 11 of the 876 pictures, at least one frame needs its original compressed
  data. Other frames in the same GIF can still use the pixel model.
- **PNG images** with reproducible DEFLATE streams are unpacked and unfiltered,
  which is possible for 62 of the 65. Storing the scanline filters separately
  lets similar icons share pixel patterns. Other images stay in their original form.
- **`CharsetCoder`** uses inverse mappings to reconstruct character conversion tables.
  Missing entries in one Chinese character grid predict its extension.
  Related grids can share the order of characters. Two sorted lists of
  Korean syllables together cover all 11,172 modern Hangul syllables.
  Character frequencies are stored as the order of characters by rank, using an earlier
  ordering when two encodings share an alphabet.
- **`NameModel` and `MozillaTextModel`** add contexts for C++ symbol names and text.
  When the linker lists the same classes in several kinds of symbol, `NameOrder`
  uses earlier traversals to suggest the next name. The text stream shares a model
  of name fragments and repeated expressions with Samba. Each archive learns its
  own weights from scratch.

Some streams start with an example to learn from. For the names of symbols, `namesOfMethods()`
writes the methods of all interfaces the way a C++ compiler would. For the constants of programs,
`listWords()` collects the strings and words of the text, and `reverseGrids()` turns the
character conversion tables in the data around. The data learns from the constants.

Anything that cannot be rebuilt exactly is coded as plain bytes.

### `mr`

`mr` is a scan of a head with a DICOM header followed by 19 slices of 512 x 512 pixels.
The core codes the header. `SliceCoder` codes the pixels one by one.

- **`Scanner`** models how the scanner corrects for distortion in its magnetic field.
  It uses the patient position in the header and a model of the field to estimate
  where each pixel was sampled. Bicubic interpolation combines four rows and
  four columns of samples at that position.
- **`WaveForecaster`** makes six forecasts from 112 neighbors. It computes the covariance of the
  scanner waves at each displacement, then applies the interpolation weights.
  A Cholesky factorization gives the prediction weights. Three forecasts
  include a squared correlation term for the way noise affects the magnitude of a weak signal.
  For brighter areas, gradients in earlier rows give more weight to forecasts that
  follow a nearby edge.
- **`LocalLeastSquares`** improves these forecasts with the weights that would have worked best
  nearby. Five of these run side by side, with 12 to 80 neighbors. All but the smallest also
  look at the same place in earlier slices. `ResidualHistogram` tracks the distribution
  of prediction errors scaled by the local error estimate.
- **`PixelNetwork`** is a small neural network that sees the neighbors, the forecasts, how wrong
  forecasts were nearby, and how the pixel was interpolated. It keeps learning from the pixels
  so far, in the background. More than a third of the scan is noise around the head, where
  weighted sums are not enough.
- **`NoiseNetwork`** learns the distribution of background pixels from synthetic scans.
  The encoder and decoder simulate the same scanner locally. An inverse fast
  Fourier transform turns simulated frequency samples into an image. In each of the 52,000
  training steps, nine tiles go through the network together, one layer after the other.
  All fast cores share the work, and any number of them gives the same network. It sees
  magnitudes and their squared deviations, and refines a Rayleigh distribution by assigning
  scores to neighboring gray levels.
  During coding it computes hidden states on demand for likely dark areas.
- **`SplitModel`** blends the predictions at each step. `PixelNetwork` predicts
  a `LogisticMixture`. Its cumulative distribution lets the coder split the
  remaining range into two parts of roughly equal probability. The coder
  repeats this until one pixel value remains.

### `nci`

`nci` lists 8,964 molecules with atom positions in a drawing, bonds and catalog entries.
`MoleculeRecordCoder` in `nci_format.cpp` sends each recognized `Molecule` to
`MoleculeCoder`, which codes only what cannot be worked out.

- **`HeavyAtomGraph`** stores the non-hydrogen atoms and their bonds. Each atom is
  coded with its bonds to earlier ones. The recent chain of atoms and bond orders helps
  predict the next link. Hydrogens follow as a count per atom.
- **`MoleculeLayoutCoder`** codes each atom's position relative to a bonded
  neighbor, using a list of shapes learned along the way. Common bond angles and
  recurring grid lines help predict how each coordinate was rounded. Separate networks
  follow the shapes and orientations for heavy atoms and for hydrogen atoms.
  Each group has a second predictor that tracks rounding errors on both axes.
  The coordinates of the heavy atoms also narrow the range of offsets that can
  place the entire drawing on the observed grid. Hydrogen positions follow from
  the printed coordinates of the parent atom and its neighbors. These give the
  starting point and direction for each bond.
  The model corrects its forecasts as each bit reveals more of the shape or position.
- **`SmilesCoder`** codes the SMILES as a walk through the molecule. It records
  where the walk starts and which way it turns at each branch. The text follows from that.
- **Atom and bond prediction** uses a `GruPredictor` with separate output heads for how
  many earlier atoms a new atom connects to, their distances in the list, the element and
  the bond orders. It learns from the sequence of all four kinds of field. A second
  network tracks the elements and available bonds of nearby atoms. The pattern of
  available bonds also helps adjust the predictions as the decoder reads each field.
- **Disconnected parts** can each have their own list of atoms followed by hydrogens.
  When the bonds stay within those parts, each uses the same code as a complete molecule.
  Charge and radical property lines usually follow from the charge codes on the atoms.
  The original lines are stored explicitly when this rule fails.
- **The structure hash** of each record looks like 64 random bits, but follows from the elements,
  bonds and charges. `structureHash` gives every atom a number and mixes in those of its
  neighbors, 32 times over, then combines all of them. If fewer than two atoms are unlike all
  others, it takes the rarest kind that there is more than one of, and adds 20 more rounds
  from each atom of that kind. This gives the right hash for all 8,964 molecules. The rules for
  charges were inferred from this corpus. Any other hash is stored as it is.
- **Catalog entries** are stored as differences where possible. A flag selects one of
  two interleaved serial sequences for each record. The decoder reconstructs
  standard registry check digits. To predict a registry serial, the model combines prefix
  counts with ranges of different sizes around the previous eight valid serials.
  Unrecognized values are stored explicitly.

A record that is not exactly what `writeRecord()` would produce is coded as text.

### `ooffice`

`ooffice` is a 32-bit Windows library from OpenOffice with 5 MB of x86 code followed
by data and tables. `PeImage` reads the PE32 headers and distinguishes file offsets
from relative virtual addresses (RVAs), measured from the image base. `ProgramCoder`
uses the layout to separate executable sections, data and the base relocation table.

- **`X86InstructionCoder`** codes instructions field by field. Prefixes and the
  opcode come first, followed where applicable by the ModR/M and SIB bytes,
  displacement and immediate. `X86InstructionState` tracks the current function
  and its instruction history. `Machine` follows register and stack values and
  tracks register writes awaiting their first use. Instructions with similar
  addressing modes share predictions for register selection.
- **Calls** name a function instead of an address. A function gets its number when something
  first mentions it, or when the code reaches it if that comes first. One that lies ahead gets
  its address later. Functions imported from other libraries have a range of numbers of their
  own, since it is easy to predict whether one is called.
  `CandidateScorer` judges each function that may be called by features such as how recently
  it was used. A second score learns how the features work together by comparing all the
  candidates for the same field. The model also compares scores from the individual
  features with the joint forecast and learns when they agree.
- **`InstructionMatchModel`** aligns instruction sequences to predict how registers
  and offsets have changed since a similar routine. The model learns how far to
  trust a match from its recent history, the strength of competing matches and
  whether it predicted earlier fields correctly. Competing matches vote on each
  byte of an operand. If the first choice proves wrong, other guesses can still
  help with the remaining bits.
- **Jumps, stack variables and object fields** are picked from the places that
  make sense. Short and long forward jumps can name the same destination by counting
  instructions. The decoder fills in the byte offsets when it reaches the target.
  Backward jumps can count instructions already seen in the current function.
  Where an instruction count does not work, the file retains a byte offset.
  `JumpTableCoder` codes switch targets and any table of case indices.
- **`CodeForecaster`** uses a `GruPredictor` to read instruction fields as one long
  sequence and learn as it goes. `ValueHistory` compares the forecast with recently
  seen values for each context. It scores whole values before the model predicts
  individual bits.
- **Data** comes first, without its pointers. Those follow after the code, when
  the functions are known. `DataWordState` tracks the current byte position and
  preceding 32-bit words. The model compares bytes at the same position in
  successive array entries. A recurrent network also uses the preceding words
  and the bytes seen so far.
  In the import address table (IAT), imported function ordinals tend to cluster
  within each library. Previously seen ordinals help predict both the next
  ordinal and the range the library uses.
- **The base relocation table** lists the RVAs of locations that need adjustment
  when the image is loaded elsewhere. For a reproducible table of HIGHLOW
  relocations, the decoder already knows most of those locations from the code
  and data. The archive stores the missing and extra locations. Other tables
  retain their original bytes.

### `osdb`

`osdb` is a table of the Open Source Database Benchmark with 100,000 rows in MySQL
format. `makeTable()` regenerates it from the data stored in `TableParameters`.

- **`ColumnValues`** generates the numbers, dates or text for each of the nine columns.
  The text uses evenly spaced seeds and the same linear congruential generator
  as `tpc.xml`.
- **Order.** The same generator shuffled each column.

The archive stores nine 31-bit generator states and the lengths of 100 different
addresses. `findTableParameters()` recovers each state by undoing the shuffle.
The value in the last row leaves few candidates, and the rows before it decide.
A table that this does not reproduce exactly goes through the core instead.

### `reymont`

`reymont` is a Polish novel as an uncompressed PDF file, made by pdfTeX. Between the letters are
numbers that say how far to move, and nearly all of them can be calculated. `unpack()` takes the
file apart into the text, its layout, and the rest.

- **Text** is one paragraph after another, without line breaks, hyphens at line ends, or numbers.
  It is most of what has to be stored. `ReymontTextModel` learns from Polish word
  endings, dialogue and repeated words, including words seen only recently.
  Three networks use gated recurrent units. The first has 144 cells and reads
  letters along with hints about the words. The second has 224 cells, takes a step
  per word, reviews earlier words in full and predicts how the next is spelled.
  Another 224-cell network revisits earlier passages to learn spelling without
  word hints. The final correction depends on how
  many letters of the word are known.
  `ValueHistory` adjusts that forecast using the stems and endings of the last five words.
- **`PdfLayoutCoder`** codes how many lines each page has and where they end, going by how far the
  spaces in a line would have to stretch. It learns which pairs of letters are moved closer
  together or further apart.
- **Typesetting** gives the numbers. `justify()` stretches the spaces of a line as TeX did, and
  `Pen` reproduces pdfTeX's rounding. Letters and moves are a whole number of units wide, and
  when the error adds up to half a unit, a 1 or -1 makes up for it. Where the file has something
  else, the difference is stored.
- **The frame** is the rest of the PDF file. Stream lengths follow from the file itself.
  `XrefOffsetPredictor` tracks object offsets to reconstruct the cross-reference table.
  `PdfNumberTransform` shortens consecutive page numbers and encodes object numbers
  as differences, with a separate history for parent references.
  The model exposes the Type 1 font programs, including character programs, and
  checks that applying the standard representation again restores each byte.

If this does not restore a file exactly, it goes through the core instead.

### `samba`

`samba` is a tar with Samba source code and manuals. `unpack()` separates the
members into a `SambaPackage`. After coding the headers and lengths, three
streams can run in parallel for text, character tables and GIFs.

- **Text** is most of it. The two PDF files are in there as well, with their pages unpacked.
  Grouping by filename brings related manuals together. `SambaTextModel` tracks the
  kind of text in each file. `SourceCodeState` follows the tokens, brackets and lines
  of source code. `MarkupState` follows the tags, and `LetterMatch` finds the same
  words again in a manual with different markup.
  The matching also recognizes strings written directly after PDF commands.
  `PdfPage` predicts how far apart the words on a page are from the widths of their letters.
  It stores small rounding corrections where it can reconstruct the PDF command exactly.
  For source code, `NameForecast` uses previous names and the parts separated by underscores
  to predict how an identifier is spelled. Another predictor follows changes in
  capitalization, punctuation and whitespace. The final prediction also uses likely
  continuations of earlier name fragments. `TokenMatch` follows repeated blocks of code
  even when local variables have new names. `ScopeForecast` tracks function arguments,
  local declarations and the fields of each record type. It learns which names fit each
  call and supplies the mixer with the change in odds for each bit of the next byte.
  `WordMemory` remembers words from earlier files, including comments and parts of
  identifiers. It tries several contexts and learns when earlier occurrences in each
  context help predict the word being spelled.
- **Manual pages** in roff can be rendered from earlier DocBook source.
  The archive stores an edit script to recover the exact original bytes. A page
  stays literal when the transformation does not apply.
- **Generated headers** often repeat the full list of public functions in a source file.
  When that list matches exactly, the decoder rebuilds it from the earlier C file.
- **Configure scripts** refer to their own line numbers. A patch that shifts those numbers
  can repeat hundreds of changes. The decoder regenerates matching groups of changes from
  the script and their starting line numbers in the two versions.
- **Code pages** are lists of characters with their names. `CharacterNames` works out the names
  of Chinese characters, Korean syllables and private characters. The others are looked up in
  the list of all characters that comes with Samba. `CodePageCoder` picks each character from
  those not used yet, by where it is relative to the last one, in Unicode and in other code
  pages. If a large sorted run complements another set, encode membership
  and recover the characters from the resulting partitions.
- **Pictures** are GIF files. Of the 102, 89 illustrate a book with diagrams
  and screenshots. The original search estimated the sharp pixels behind
  57 downscaled screenshots.
  A second search allows three source cells per group of four samples.
  It uses character masks from the current image for console text and
  finds three more matches on this input, one dialog and two consoles.
  `screenshot_finder` locates the samples and identifies the shades.
  `ScreenshotSolver` uses beam search to estimate the original pixels two rows at
  a time. `ScreenshotCoder` stores the estimate. `render()` scales it down again.
  The archive corrects the pixels that differ from the input. `ScreenshotPixelCoder`
  predicts pixel values from their neighbors. For diagrams it also predicts how
  many of sixteen samples are bright and any correction to the rounded gray level.
  `PixelNeighborIndex` finds similar neighborhoods in earlier pixels using the
  sum of absolute differences.

For GIFs, the archive records exceptions to the LZW encoding and any
irregular data sub-block lengths. `decodeZlibPrefix()` unpacks a PDF stream
only if recompressing it reproduces every original byte, including the zlib
header and Adler-32 checksum. Other streams stay in the PDF frame.

### `sao`

`sao` is a star catalog. `StarCoder` codes each of the 258,997 stars as whole numbers.

- **`Star`** turns the floating-point numbers of the file into the whole numbers that they were
  computed from, such as 0.01 seconds of arc, and back into exactly the same bits.
- **`SourceGrid`** predicts the last digit of each position. Several older catalogs had one
  digit less, and the digit was filled in when the stars were moved to where they were in 1950.
  For one strip of sky, undoing precession to 1900 and accounting for both stages of
  rounding reveals the earlier grid. The model spreads each observation across
  nearby offsets in that grid. It calculates several offsets at once by keeping
  a second copy of the grid beside the first.
- **Positions** use the local density of stars and the area of the sky at each declination.
  The same arc spans more right ascension near the poles, so the estimated
  spacing grows as the strips narrow.
  For close pairs, the first star helps predict the separation and spectrum of the second.
  The first bit of the brightness code splits the usual range at magnitude 8.5.
  The spectral type also depends on brightness and the star’s latitude in the Galaxy.
- **`ProperMotionModel`** uses location, spectrum and brightness to predict both
  components of proper motion together. For close pairs it also considers whether
  the two stars are moving together. Two networks adapt at different rates to track
  local and broader trends. `CdfSymbolModel` uses cumulative probabilities to code
  each component. The first component helps predict the second. Motion errors
  on nearby stars help correct both the center and spread of the forecasts.

### `webster`

`webster` is Webster's Unabridged Dictionary of 1913, as a Project Gutenberg text with HTML-like
markup. `webster_format.cpp` condenses it before the core sees it.

- **Line breaks** follow from the width of the lines, so `line_wrapping` codes only where they
  differ from what that predicts.
- **Markup** uses single bytes for frequent tags, tag pairs and character entities
  (`markup_codes`).
- **Syllable marks** in headwords and derived words (`*`, `"`, `` ` ``) are taken out and coded by
  a model of their own that looks at the surrounding letters, the previous headword and
  any pronunciation after the current headword (`syllable_marks`).

`DictionaryModel` adds contexts for the text that is left. `EntryState` follows the element that
the text is in (headword, definition, quotation, etymology, and so on), the headword, the part of
speech, the subject such as "(Bot.)", and the language of the etymology. `SpellingGuide`
expects a word to be spelled like the headword, the headword before or the latest foreign
word.
`english_contexts` in the core follow the latest words, their stems and endings, and the letter
that came next the last time a word started the same way.

`SpellingForecast` predicts the next character. `LexicalForecast` learns which letters can
follow each word prefix. `WordCooccurrencePredictor` links words that appear in the
same definitions.
`GrammarForecast` gives more weight to spellings used in the likely grammatical role of
the next word. Up to 28 common words and their following spaces can use short
codes. The archive stores their spellings. The model learns from the expanded
words and from changes of prefix or ending between headings and related words.
Each worker also uses the repeated word fragments and expressions in its own section.
The coder averages that correction with the original forecast. A final
adjustment uses the position within the dictionary entry. Each worker
inherits those weights from the shared prefix and learns its local context.

`HeadingModel` codes the spellings and closing tags of headwords in dictionary order.
It uses earlier spellings and capitalization to predict each new word. `HeadwordForecast`
adds alphabetical order and the changes of ending observed between consecutive headwords.
`HeadingOrder` learns likely next letters from recent suffixes and the previous
heading. Out-of-order entries always remain possible.
The decoder reads that stream first. Both sides build a prefix tree from the headwords,
giving smaller weights to possible derived forms such as plurals. `LexiconForecast`
walks that tree to predict letters in definitions, including references to entries much
later in the file. Each worker tracks eight word forms inferred from suffixes.
It adjusts their weights using the preceding word, the last two forms, markup
and the entry’s part of speech. Cross-references favor uninflected spellings.

The opening tags stay in the main text. When a worker encounters one it takes the
spelling from the headword stream and trains on the bytes in their original position.
An offset and one flag let each worker start even when its section begins inside a
headword.

For the full dictionary, one worker codes the first 2,350,000 bytes of condensed
text with help from other threads. Five more workers continue from copies of its
model. The six workers then code separate sections at the same time. They
share a read-only copy of the large context tables from the first part. Each
keeps what is new in a small table of its own.
Every 8,192 bytes they move that to tables that all of them share, and exchange word
associations and repeated passages. They assign the same numbers to newly observed
spelling continuations in each section. They also average the weights of the neural networks
and mixers. Only workers that trained a particular token, shared word prefix or set of
mixer weights during that block contribute to its average. The decoder combines the
sections in the same order, so thread scheduling cannot change the output.

The shared context tables store the first observation of a half-byte in an eight-byte
record. They allocate a full set of counters only when that context occurs again.

### `x-ray`

`x-ray` is a scanned X-ray image with 12 bits per pixel, and most of what has to be stored is
noise. `ImageCoder` predicts each pixel and the likely error using earlier pixels.

- **`Interference`** estimates two faint waves that start anew in each row,
  a steady tone and a pattern of columns. No single pixel shows them, but over a
  row they add up. Without them, the pixels are easier to predict.
- **`Stage`** improves an estimate of the pixel. Its experts learn from pixels nearby, from
  those of similar brightness, or with a small neural network, and it blends what they say. Four
  stages follow each other, and each sees the predictions of the earlier ones. After each row,
  several threads use `NormalEquations` to update the regression weights.
- **`Calibration`** learns from recently decoded pixels when to shift the prediction and
  when to widen or narrow its error distribution. It fits a three-component
  `GaussianMixture`. The model averages its weights over roughly 100 batches
  to reduce the effect of random noise on the next prediction.
- **`ResidualScaleModel`** predicts the scale of the error from brightness
  and recent prediction errors.
- **`PixelCoder`** turns this into yes-or-no questions of about equal surprise, and mixes several
  distributions to predict the answers. It starts with most of the weight on the
  calibrated distribution and adapts slowly to avoid following random noise.

## Reproducibility

The decoder must reproduce the arithmetic used by the encoder for every prediction.
Standard library logarithms and exponentials can differ between systems. The shared
predictors use approximations in `stretch_squash.h` built from basic floating-point operations.
The build disables implicit fusion of multiplications and additions. Some paths use
explicit fused multiply-adds. Encoder-only decisions such as the Dickens word grouping
can use standard library logarithms because the archive carries the resulting codes.

## Explainers

[eppie.github.io/silpack](https://eppie.github.io/silpack/) explains the shared core and how each
of the 12 files is compressed, with examples from the files themselves. Add a file name to link
to its section, such as [`#sao`](https://eppie.github.io/silpack/#sao). The source is
`docs/index.html`, a single file that also works offline.

Its archive sizes and times are those of commit 572885e, the same as in the release table above. The costs
of the parts within each file were measured at commit 53c0007, unless the page says otherwise, so
they don't add up exactly to the archive sizes.
