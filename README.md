# silpack

A lossless compressor for the Silesia corpus, written from scratch in C++20 with no
dependencies. Each corpus file has its own archive. Both directions start with the
same built-in rules and learn as they go. No external model, dictionary or other corpus
file is needed to decode an archive. The source is available under the
[MIT License](LICENSE).

## Silesia results

The 12 reference archives total **19,571,441 bytes**. The models are tuned to
this corpus. In particular, the 76-byte `osdb` archive stores the generator
states and address lengths needed to reconstruct the synthetic table. The
XML model also reproduces the generator used for `tpc.xml`.

| File | Original bytes | Compressed bytes | Encode s | Encode B/s | Decode s | Decode B/s |
|---|---:|---:|---:|---:|---:|---:|
| `dickens` | 10,192,446 | 1,775,934 | 457.234 | 22,292 | 419.273 | 24,310 |
| `mozilla` | 51,220,480 | 3,916,760 | 562.528 | 91,054 | 502.418 | 101,948 |
| `mr` | 9,970,564 | 1,175,250 | 473.548 | 21,055 | 406.213 | 24,545 |
| `nci` | 33,553,445 | 214,228 | 34.653 | 968,265 | 36.876 | 909,892 |
| `ooffice` | 6,152,192 | 1,009,943 | 423.969 | 14,511 | 322.881 | 19,054 |
| `osdb` | 10,085,684 | 76 | 0.429 | 23,535,849 | 0.055 | 183,731,008 |
| `reymont` | 6,627,202 | 515,267 | 399.780 | 16,577 | 353.657 | 18,739 |
| `samba` | 21,606,400 | 1,445,069 | 457.381 | 47,239 | 453.690 | 47,624 |
| `sao` | 7,251,944 | 1,806,541 | 11.215 | 646,653 | 11.432 | 634,365 |
| `webster` | 41,458,703 | 4,107,558 | 574.177 | 72,205 | 488.707 | 84,834 |
| `x-ray` | 8,474,240 | 3,394,302 | 148.776 | 56,960 | 150.334 | 56,369 |
| `xml` | 5,345,280 | 210,513 | 249.994 | 21,382 | 214.417 | 24,929 |
| **Total** | **211,938,580** | **19,571,441** | | | | |

All 12 reference archives decoded byte for byte on an Apple M4 Max with 128 GB
of memory. After the latest refactor, we reconfirmed both directions on ten
files and compression on `mozilla`. The repeat checks for `mozilla` decoding and
both directions on `samba` are incomplete.

The table reports times for the codec in a Release build,
excluding file I/O. The reported times are from individual runs under varying background
load. Encode and decode times can come from separate runs with byte-identical
archives. Some measurements predate speed improvements that preserved the
compressed bytes. Rates use the original file size in both directions. Some
earlier timings were rounded to hundredths of a second before calculating
throughput.

All times in the table are below ten minutes per direction. Webster’s encode
took 574.37 seconds including file I/O with no other codec running. Under heavy
concurrent load, individual runs on several files exceeded ten minutes.
Run these benchmarks one at a time for more consistent timings.

<details>
<summary>Earlier sizes and savings by file</summary>

The earlier archive sizes are the starting measurements for this optimization.
The last column is the original measurement with only the shared core enabled.

| File | Earlier bytes | Saved bytes | Core alone, bytes |
|---|---:|---:|---:|
| `dickens` | 1,868,739 | 92,805 | 2,020,854 |
| `mozilla` | 4,775,063 | 858,303 | 11,208,073 |
| `mr` | 1,219,311 | 44,061 | 2,087,333 |
| `nci` | 270,016 | 55,788 | 942,544 |
| `ooffice` | 1,039,278 | 29,335 | 1,839,235 |
| `osdb` | 76 | 0 | 2,139,972 |
| `reymont` | 533,231 | 17,964 | 825,270 |
| `samba` | 1,502,164 | 57,095 | 2,825,991 |
| `sao` | 1,817,625 | 11,084 | 4,326,252 |
| `webster` | 4,267,254 | 159,696 | 5,275,554 |
| `x-ray` | 3,396,052 | 1,750 | 3,604,154 |
| `xml` | 214,146 | 3,633 | 280,901 |

</details>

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
other computers. Archives are the same either way.

The decoder defaults to a 1 GiB limit on the declared output and individual
decoded streams. Some formats also apply it to expanded contents or metadata.
Pass a byte count as the last argument to change it for one archive.

```
build/silpack d xml.xpk xml.out 2147483648  # allow up to 2 GiB
```

Models and parallel workers use additional memory. Checks on headers,
lengths and stream endings catch many malformed archives. The format has
no checksum, so these checks cannot detect every change to the data.

Both commands report elapsed seconds and bytes per second. To measure both directions
and check the result without creating archives, pass one or more inputs to the test binary.

```
build/silpack_tests ../xml ../nci
```

To compress and decompress the corpus one file at a time, run `./benchmark.sh`. It shows the
size and both times of each file, and checks that the file comes back unchanged. It looks for
the corpus in the parent directory or in `~/silesia`.
Use `-c` for another directory, `-o` to keep the archives, and name files to run only those.

To reproduce the total and check each decoded file against the original, run

```
build/silpack_tests ../dickens ../mozilla ../mr ../nci ../ooffice ../osdb \
  ../reymont ../samba ../sao ../webster ../x-ray ../xml
```

You can also run the 12 round trips with `ctest --test-dir build -L corpus --output-on-failure`.
For a refactor, keep a known-good `.xpk` next to each input and run the stricter
comparison instead. It checks both the encoded archive and the decoded contents
byte for byte, reports the compressed total, and leaves the reference files untouched.

```
build/silpack_tests --verify ../osdb ../sao   # selected inputs
cmake --build build --target verify_archives  # complete corpus
```

CMake looks for corpus files in the parent directory by default. Set
`-DCORPUS_DIR=/path/to/silesia` at configure time to use another directory.

Most files keep four or more cores busy. `osdb` and `sao` need only one. The number of cores
changes how long a file takes, but not the archive. The larger models use several gigabytes
of memory per file. Webster trains several workers in parallel and used about 49 GB in the
measured run. Run the corpus tests one at a time on a machine with enough memory.

With one archive per input in the corpus directory, this Bash or Zsh command
counts the compressed bytes without running the codec.

```
wc -c ../{dickens,mozilla,mr,nci,ooffice,osdb,reymont,samba,sao,webster,x-ray,xml}.xpk
```

Each archive decodes independently. Keep the matching executable or source revision with
archived results. Changes to the prediction models can change the bitstream, and the file
header does not identify the model revision.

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
| `progress` | Counts finished work, for the display of `-v` |
| `bytes.h`, `hash.h` | The type for a series of bytes, and hash functions |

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
4. Four `Refiner`s, and any that the file model adds, correct the outcome from past
   experience. A last mixer weighs their opinions.

File models can also give a probability for every possible next byte. The mixer sees how
much probability each side of a bit has among the bytes still possible. `SequenceNetwork`
learns these forecasts with gated recurrent units. For Reymont, `TextForecast` gives the
network the current word, the previous word and information about the surrounding text.
Both directions start with the same parameters and train on the symbols as they go. At the
end of each training window, the network goes back through its steps to find out how the
weights should change. It adds up the changes to the recurrent weights in batches of eight
steps, always in the same order, which reduces memory traffic. The new weights come into use
one window later, so another thread can work them out in the meantime.
`ReviewNetwork` revisits short passages of the decoded prefix between training windows.
It keeps separate state for those passages and shares the learned weights.

The models in `symbols/` predict one symbol at a time, bit by bit. `SymbolModel` blends a few
contexts. `FieldModel` and `BlendedSymbolModel` also take guesses at the symbol, and forecasts
with a probability for each of its values:

- **`ChanceTree`** (`model/chance_tree.h`) adds up a forecast once per symbol, for every
  prefix of its bits. The chance of the next bit then follows from two of these sums.
- **`LogitCorrection`** (`model/logit_correction.h`) learns how much to add to a forecast. Each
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
   `src/files/all_formats.cpp`. The first matching entry wins. Its position is the archive ID.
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
updating the contexts of a `BlendedPredictor`. Give it an estimate of the time that one
thread needs: a share has to be worth 400 nanoseconds, so small steps are not split. Every
thread that calls this has a `Team` of its own, with up to four threads including itself. The
fast cores that no thread is busy on are divided among the teams, so each gets more help as
others finish. The helpers watch for the next step, and go to sleep when none comes for a
while. The result must not depend on the number of shares, or other computers could not decode
the archive.

A `SequenceNetwork` leaves its training to an `Assistant`, unless the network is so small
that its own thread can do it quickly. Either way, the new weights come into use one training
window later, however long the training takes, so this does not depend on the computer either.
When a model has several networks that don't depend on each other, `Assistant::together` runs
them at the same time.

### `xml`

`xml` is a tar of 21 XML files. `xml_format.cpp` puts them in a different order: the W3C
specifications, then the plays, then the rest. `XmlModel` adds contexts for tags, values
and words, and knows some particular files:

- **Specifications and plays** share a spelling model. It revisits earlier passages and
  uses the surrounding element and previous word as clues to the next character.
  A word model learns which letters can follow each prefix given the current
  XML element and the stems and endings of recent words. In the plays, earlier
  lines from the same speaker also help predict how a word continues.
- **`tpc.xml`** is sample data from the TPC database benchmark. Its random-looking text came
  from a simple random number generator. `TpcData` runs the same generator from the same
  seeds, so the contents are known in advance and the file costs about 1 KB.
- **`stats1.xml` and `stats2.xml`** are baseball statistics. `PlayerRecord` works out earned
  runs from the ERA and innings, and relates the other numbers to each other. The second
  file repeats most of the first.

### `dickens`

`dickens` is 14 texts by Charles Dickens, as plain text from Project Gutenberg: novels,
stories, a travel book and a history of England.
`dickens_format.cpp` rewrites the text before the core sees it:

- **`line_wrap`** joins the lines of each paragraph. `WrapCoder` codes where the line breaks
  were, and nearly all of them follow from the width of the lines.
- **`word_codes`** writes each word as its class and then which word of the class it is.
  `classifyWords()` groups words by their neighbors and the punctuation between phrases.
  It accounts for the cost of scoring every word in a class on each occurrence.
  Classes with similar predecessors get codes with common binary prefixes.
  The 58 most common words have a code of their own.
  Words seen twice have their own class. Words used only once share a code followed
  by their spelling and never enter the list of candidates for later words.
  A capital at the start of a word becomes a mark before it.

`EnglishModel` adds contexts for the result: the latest words and their classes, sentences and
quotations. `WordForecast` predicts which member of a word class to expect and what comes
between words. Its larger network revisits early passages while it learns the vocabulary.
`WordCache` learns which words tend to occur near each other and which ones are names.
At the start of a word, `ValueHistory` uses recent words, their classes and quotation
marks to adjust the chances of each class. `ByteNetwork` learns directly from the
rewritten text, including every space.

### `mozilla`

`mozilla` is a tar of the Mozilla browser for Tru64 UNIX on the Alpha processor: programs and
libraries, zip archives, pictures and text. `mozilla_format.cpp` takes it apart, including the zips
inside, and codes each kind of content in a stream of its own:

- **`CodeCoder`** codes machine code one instruction at a time, field by field. It keeps track
  of registers, jump targets, and which function or variable an address stands for. Recurrent
  predictions for Alpha instructions use the preceding operations, register uses and offsets.
  The models learn from a single instruction stream across all programs and libraries.
  For a memory access, the model predicts the base register first. It tracks which
  instructions supplied each register's value and where the code used it afterward.
  Each function starts with fresh records for incoming argument registers,
  pending results and values saved to the stack. These help predict operations,
  register choices and branches before and after a call.
  Recent fields help correct the forecast as each bit becomes known.
  `branches.cpp` tracks call targets and branch labels. `GlobalSlots` learns which
  slots in the global offset table an instruction can refer to.
- **`ObjectCoder`** codes the tables of a program. Hash tables follow from the names and the
  relocations. In 122 of the 134 programs and libraries, the linker sorted the relocations
  with an old, unstable quicksort. `findLinkOrder()` searches for the order they had before,
  which is much easier to predict, and sorting again restores the file. For 94 of
  them it finds the exact order. The others need corrections, which are stored.
  For difficult tables the encoder uses the sections that pointers refer to and
  fits the first two levels of the sort before comparing the complete order.
- **Stack restoration records** describe the space each function reserved on entry
  and where it saved registers. The procedure table locates the opening instructions.
  Their operands usually give the record contents, so only differences need coding.
- **`BinaryModel`** looks at the same byte position in successive 2-, 4-, 8- and
  16-byte array elements. It combines these patterns with a small recurrent network
  for constants and data. During decoding, pointer reconstruction can run as soon
  as the constants are available.
- **`InterfaceCoder`** codes type libraries, which tell scripts what methods the components have.
  `readTypeLibrary()` drops all positions, since they follow from the rest. `InterfaceIdCoder`
  finds most of the random-looking ids among the constants of the programs.
- **`PictureCoder`** codes GIF pictures as pixels. `packGif()` repeats the choices of the
  original encoder, so the same bytes come out. In 11 of the 876 pictures, a frame that it
  cannot repeat stays compressed.
- **PNG images** with reproducible Deflate streams are unpacked and unfiltered, which is
  possible for 62 of the 65. Storing the row filters separately lets similar icons share
  pixel patterns. Other images stay in their original form.
- **`CharsetCoder`** uses the reverse mapping to reconstruct character conversion tables.
  Missing entries in one Chinese character grid predict its extension.
  Character frequencies are stored as the order of characters by rank, using an earlier
  ordering when two encodings share an alphabet.
- **`NameModel` and `TextModel`** add contexts for the names of C++ symbols and for text.

Some streams start with an example to learn from. For the names of symbols, `namesOfMethods()`
writes the methods of all interfaces the way a C++ compiler would. For the constants of programs,
`listWords()` collects the strings and words of the text, and `reverseGrids()` turns the
character conversion tables in the data around. The data learns from the constants.

Anything that cannot be rebuilt exactly is coded as plain bytes.

### `mr`

`mr` is a scan of a head: a DICOM header, then 19 slices of 512 x 512 pixels. The core codes
the header. `SliceCoder` codes the pixels one by one:

- **`Scanner`** knows how the image was made. The scanner measures waves up to some frequency,
  and computes an image from them. That image is bent, because the magnets are not perfect, so
  the scanner takes each pixel from a slightly different place and interpolates. The header says
  where the patient was, and from that follows the place for each pixel.
- **`WaveForecaster`** makes six forecasts from 112 neighbors. It computes the covariance of the
  scanner waves at each displacement, then applies the interpolation weights. Three forecasts
  include a squared correlation term for the way noise affects the magnitude of a weak signal.
- **`LocalLeastSquares`** improves these forecasts with the weights that would have worked best
  nearby. Five of these run side by side, with 12 to 80 neighbors. All but the smallest also
  look at the same place in earlier slices.
- **`PixelNetwork`** is a small neural network that sees the neighbors, the forecasts, how wrong
  forecasts were nearby, and how the pixel was interpolated. It keeps learning from the pixels
  so far, in the background. More than a third of the scan is noise around the head, where
  weighted sums are not enough.
- **`NoiseNetwork`** learns the distribution of background pixels from synthetic scans.
  The encoder and decoder simulate the same scanner locally. In each of the 14,500
  training steps, nine tiles go through the network together, one layer after the other.
  All fast cores share the work, and any number of them gives the same network. It sees
  magnitudes and their squared deviations, and refines a Rayleigh distribution by assigning
  scores to neighboring gray levels.
  During coding it computes only the states needed for predictions in dark areas.
- **`SplitModel`** blends all of these. A pixel is coded by splitting the range of possible
  values in two, again and again, where the network finds both sides about equally likely.

### `nci`

`nci` is a list of 8,964 molecules: atoms with their positions in a drawing, bonds, and
some catalog entries. `nci_format.cpp` reads each record as a `Molecule` and `MoleculeCoder`
codes only what cannot be worked out:

- **`Skeleton`** has the atoms other than hydrogen, and how they are connected. Each atom is
  coded with its bonds to earlier ones. The recent chain of atoms and bond orders helps
  predict the next link. Hydrogens follow as a count per atom.
- **`LayoutCoder`** codes the drawing. Each atom has a place relative to one it is bonded to,
  picked from a list of shapes that is learned along the way. Common bond angles and
  recurring grid lines help predict how each coordinate was rounded. Separate networks
  follow the shapes and orientations for heavy atoms and for hydrogen atoms.
  Each group has a second predictor that tracks rounding errors on both axes.
  The coordinates of the heavy atoms also narrow the range of offsets that can
  place the entire drawing on the observed grid. Hydrogen positions follow from
  the printed coordinates of the parent atom and its neighbors. These give the
  starting point and direction for each bond.
  The model corrects its forecasts as each bit reveals more of the shape or position.
- **`SmilesCoder`** codes the SMILES as a walk through the molecule: where it starts, and
  which way it turns at each branch. The text follows from that.
- **Atom and bond prediction** uses a recurrent network with separate outputs for how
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
  neighbors, 32 times over, then combines all of them. If the atoms look too much alike, it
  repeats this from each of the most common kind. This gives the right hash for all 8,964
  molecules. Any other hash is stored as it is.
- **Catalog entries** are stored as differences where possible. The decoder reconstructs
  standard registry check digits.
  To predict a registry serial, the model combines prefix counts with ranges of
  different sizes around the previous eight valid serials.
  Unrecognized values are stored explicitly.

A record that is not exactly what `writeRecord()` would produce is coded as text.

### `ooffice`

`ooffice` is a Windows library from OpenOffice: 5 MB of x86 code, then data and tables.
`ProgramCoder` takes it apart and codes each part as what it means:

- **Instructions** are coded field by field: opcode, registers, then numbers. `Machine` follows
  what each register and stack slot holds, so the models know what is waiting to be used.
  Instructions with similar addressing modes share predictions for register selection.
- **Calls** name a function instead of an address. A function gets its number when something
  first mentions it, or when the code reaches it if that comes first. One that lies ahead gets
  its address later. Functions imported from other libraries have a range of numbers of their
  own, since it is easy to predict whether one is called.
  `CandidateScorer` judges each function that may be called by features such as how recently
  it was used. A second score learns how the features work together by comparing all the
  candidates for the same field.
- **Jumps, stack variables and object fields** are picked in the same way from the places that
  make sense. Short and long forward jumps can name the same destination by counting
  instructions. The decoder fills in the byte offsets when it reaches the target.
  Backward jumps can count instructions already seen in the current function.
  Where an instruction count does not work, the file retains a byte offset.
- **`CodeForecaster`** is a small neural network that reads the code as one long sequence and
  learns as it goes. `ValueHistory` compares the forecast with recently seen values for
  each context. It scores whole values before the model predicts individual bits.
- **Data** comes first, without its pointers. Those follow after the code, when the functions
  are known. The model compares bytes at the same position in successive array
  entries. A recurrent network also follows the bytes and the preceding 32-bit words.
  Imported function numbers tend to cluster within each library. Previously seen
  numbers help predict both the next number and the range the library uses.
- **The relocation table** lists where the addresses are, which is known by then, so only
  exceptions are stored.

### `osdb`

`osdb` is a table of the Open Source Database Benchmark with 100,000 rows, in the format of
MySQL. Its contents look random, but a program made them, and `makeTable()` can make them again:

- **Values.** Each of the nine columns is a list of evenly spaced numbers, dates or texts. The
  texts come from the same random number generator as the one in `tpc.xml`. An evenly spaced
  number is the seed of each.
- **Order.** Each column was shuffled with that generator, too.

So the compressed file holds only where the generator was when it shuffled each column, nine
numbers of 31 bits, and how long the 100 different addresses are. The compressor finds the nine
numbers by undoing the shuffles: the value in the last row leaves few candidates, and the rows
before it decide. A table that this does not reproduce exactly goes through the core instead.

### `reymont`

`reymont` is a Polish novel as an uncompressed PDF file, made by pdfTeX. Between the letters are
numbers that say how far to move, and nearly all of them can be calculated. `unpack()` takes the
file apart into the text, its layout, and the rest:

- **Text** is one paragraph after another, without line breaks, hyphens at line ends, or numbers.
  It is most of what has to be stored. `TextModel` learns from Polish word endings, dialogue
  and repeated words, including words that have appeared only recently. It has three
  recurrent networks. One with 144 cells reads letters along with hints about the words. One
  with 224 cells takes a step per word and forecasts how the next is spelled. Another with
  224 cells revisits earlier passages to learn spelling without word hints.
  `ValueHistory` adjusts that forecast using the stems and endings of the last five words.
- **`LayoutCoder`** codes how many lines each page has and where they end, going by how far the
  spaces in a line would have to stretch. It learns which pairs of letters are moved closer
  together or further apart.
- **Typesetting** gives the numbers. `justify()` stretches the spaces of a line as TeX did, and
  `Pen` repeats how pdfTeX rounded: letters and moves are a whole number of units wide, and
  when the error adds up to half a unit, a 1 or -1 makes up for it. Where the file has something
  else, the difference is stored.
- **The frame** is the rest of the PDF file. The lengths of streams, the table of positions, and
  the page numbers follow from the file itself. Object numbers become relative to the last one.

If this does not restore a file exactly, it goes through the core instead.

### `samba`

`samba` is a tar with the source code and manuals of Samba. `unpack()` sorts it into parts that
do not depend on each other, and they are coded at the same time:

- **Text** is most of it. The two PDF files are in there as well, with their pages unpacked.
  Versions of the same manual are next to each other. `TextModel` knows what kind of text each
  file is: `CodeState` follows the tokens, brackets and lines of source code, `MarkupState`
  the tags, and `LetterMatch` finds the same words again in a manual with different markup.
  The matching also recognizes strings written directly after PDF commands.
  `PdfPage` predicts how far apart the words on a page are from the widths of their letters.
  It stores small rounding corrections where it can reconstruct the PDF command exactly.
  For source code, `NameForecast` uses previous names and the parts separated by underscores
  to predict how an identifier is spelled. `TokenMatch` follows repeated blocks of code
  even when local variables have new names. `ScopeForecast` tracks function arguments,
  local declarations and the fields of each record type. It learns which names fit each
  call and supplies the mixer with the change in odds for each bit of the next byte.
  `WordMemory` remembers words from earlier files, including comments and parts of
  identifiers. It tries several contexts and learns when earlier occurrences in each
  context help predict the word being spelled.
- **Generated headers** often repeat the full list of public functions in a source file.
  When that list matches exactly, the decoder rebuilds it from the earlier C file.
- **Configure scripts** refer to their own line numbers. A patch that shifts those numbers
  can repeat hundreds of changes. The decoder regenerates matching groups of changes from
  the script and their starting line numbers in the two versions.
- **Code pages** are lists of characters with their names. `CharacterNames` works out the names
  of Chinese characters, Korean syllables and private characters. The others are looked up in
  the list of all characters that comes with Samba. `CodePageCoder` picks each character from
  those not used yet, by where it is relative to the last one, in Unicode and in other code
  pages.
- **Pictures** are GIF files. 89 of the 102 are figures of a book, gray screenshots that were
  scaled down to fit a page. For 57 of these, the compressor finds the sharp screenshot:
  `screenshot_finder` works out where the samples were taken and which few shades there are, and
  `ScreenshotSolver` the pixels. `ScreenshotCoder` stores the screenshot, `render()` scales it down
  again, and only the pixels that differ are corrected. `PictureCoder` predicts each pixel, of
  screenshots and of pictures, from the ones around it, and from the most similar places so far.

The files that were compressed in the first place, GIF and PDF, are compressed again in exactly
the same way when unpacking. The few places where the original program did something else are noted.

### `sao`

`sao` is a star catalog. `StarCoder` codes each of the 258,997 stars as whole numbers:

- **`Star`** turns the floating-point numbers of the file into the whole numbers that they were
  computed from, such as 0.01 seconds of arc, and back into exactly the same bits.
- **`SourceGrid`** predicts the last digit of each position. Several older catalogs had one
  digit less, and the digit was filled in when the stars were moved to where they were in 1950.
  For one strip of sky, undoing precession to 1900 and accounting for both stages of
  rounding reveals the earlier grid. The model spreads each observation across
  nearby offsets in that grid. It calculates several offsets at once by keeping
  a second copy of the grid beside the first.
- **Positions** use the local density of stars and the area of the sky at each declination.
  The average spacing in right ascension scales with the width of each new strip.
  For close pairs, the first star helps predict the separation and spectrum of the second.
  The first bit of the brightness code splits the usual range at magnitude 8.5.
  The spectral type also depends on brightness and the star’s latitude in the Galaxy.
- **`MotionModel`** uses location, spectrum and brightness to predict both components of
  motion together. For close pairs it also considers whether the two stars are
  moving together. Two networks adapt at different rates to track local and broader
  trends. The first component of motion helps predict the second.

### `webster`

`webster` is Webster's Unabridged Dictionary of 1913, as a Project Gutenberg text with HTML-like
markup. `webster_format.cpp` condenses it before the core sees it:

- **Line breaks** follow from the width of the lines, so `line_wrapping` codes only where they
  differ from what that predicts.
- **Markup**: frequent tags, tag pairs and character entities become single bytes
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
follow each word prefix. `TopicForecast` links words that appear in the same definitions.
`GrammarForecast` gives more weight to spellings used in the likely grammatical role of
the next word.

`HeadingModel` codes the spellings and closing tags of headwords in dictionary order.
It uses earlier spellings and capitalization to predict each new word. `HeadwordForecast`
adds alphabetical order and the changes of ending observed between consecutive headwords.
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

For the full dictionary, one worker codes the first 2,350,000 bytes of condensed text, with
the help of all processors. Then eight others continue from a copy of its model, and all nine
code separate sections at the same time. They read what the first one learned about each
context from the same tables, and only keep what is new in their own.
Every 8,192 bytes they exchange word associations, repeated passages and context
statistics. They also average the weights of the neural networks and mixers. Only
workers that trained a particular token, shared word prefix or set of mixer weights
during that block contribute to its average. The decoder combines the sections in
the same order, so thread scheduling cannot change the output.

The shared context tables store the first observation of a half-byte in an eight-byte
record. They allocate a full set of counters only when that context occurs again.

### `x-ray`

`x-ray` is a scanned X-ray image with 12 bits per pixel, and most of what has to be stored is
noise. `ImageCoder` predicts each pixel, and how far off that may be, from those before it:

- **`Interference`** finds what the scanner added to the image: two faint waves that start anew
  in each row, a steady tone, and a pattern of columns. No single pixel shows them, but over a
  row they add up. Without them, the pixels are easier to predict.
- **`Stage`** improves an estimate of the pixel. Its experts learn from pixels nearby, from
  those of similar brightness, or with a small neural network, and it blends what they say. Four
  stages follow each other, and each sees the predictions of the earlier ones. After each row,
  several threads find the new weights for the experts that use weighted sums.
- **`Calibration`** learns from recently decoded pixels when to shift the prediction and
  when to widen or narrow its error distribution. The model predicts with an
  average of its weights over roughly 100 batches, reducing the effect of random
  noise on the next prediction.
- **`SpreadModel`** predicts how strong the noise is, which depends on brightness.
- **`PixelCoder`** turns this into yes-or-no questions of about equal surprise, and mixes several
  distributions to predict the answers. It starts with most of the weight on the
  calibrated distribution and adapts slowly to avoid following random noise.

## Reproducibility

The decompressor must compute exactly the same floating-point numbers as the compressor.
All of them come from additions, multiplications, divisions, square roots, and fused
multiply-adds, which give the same result on every computer. `logistic.h` has a logarithm
and an exponential made of these, because those of the standard library may differ between
systems. The build keeps the compiler from fusing multiplications and additions by itself.

## Explainers

`docs/index.html` explains the shared core and how each of the 12 files is compressed, with
examples from the files themselves. Open it in a browser; it needs no network. Add a file name
to link to its section, such as `docs/index.html#sao`. Its sizes and costs are those of
revision 53c0007.
