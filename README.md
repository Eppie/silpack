# silpack

A lossless compressor for the Silesia corpus, written from scratch in C++20 with no
dependencies. One binary compresses any file, but only the size of the corpus files
matters for design decisions.

| File | Original | Compressed | Core alone |
|---|---|---|---|
| `xml` | 5,345,280 | 214,146 | 280,901 |
| `nci` | 33,553,445 | 270,016 | 942,544 |
| `dickens` | 10,192,446 | 1,868,739 | 2,020,854 |
| `mozilla` | 51,220,480 | 4,775,063 | 11,208,073 |
| `mr` | 9,970,564 | 1,219,311 | 2,087,333 |
| `ooffice` | 6,152,192 | 1,039,278 | 1,839,235 |
| `osdb` | 10,085,684 | 76 | 2,139,972 |
| `reymont` | 6,627,202 | 533,231 | 825,270 |
| `samba` | 21,606,400 | 1,502,164 | 2,825,991 |
| `sao` | 7,251,944 | 1,817,625 | 4,326,252 |
| `webster` | 41,458,703 | 4,267,254 | 5,275,554 |
| `x-ray` | 8,474,240 | 3,396,052 | 3,604,154 |

Each corpus file has code of its own. Any other file goes through the shared core alone, or
through the code for the corpus file that it resembles.

## Build and run

```
cmake -S . -B build && cmake --build build -j
ctest --test-dir build -j --output-on-failure

build/silpack c ../xml xml.xpk      # compress
build/silpack d xml.xpk xml.out     # decompress
```

`xml` takes about 75 seconds and 6 GB of memory in each direction. `nci` takes 3 seconds, `sao`
takes 6, and `osdb` less than one. `reymont` takes half a minute and 14 GB, `dickens` about two
minutes and 17 GB, `mr` a little over two minutes and 2.5 GB, `x-ray` 2 to 3 minutes and 0.5
GB, `ooffice` 4 to 5 minutes and 16 GB, `mozilla` 4 to 5 minutes and 18 GB, `samba` 5 to 6
minutes and 25 GB, and `webster` 18 to 20 minutes and 26 GB.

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
| `model/` | Learns from the contexts, and blends their predictions. Most of the time goes here |
| `symbols/` | An alternative to predicting bytes: codes small numbers, each with contexts chosen by the caller |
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

If the input resembles something that the decompressor knows by then, return that from
`example()` of `FileFormat`. The model learns from it before the first byte.

Some files are smaller when only their contents are stored, such as names and numbers, and the
bytes are worked out from those. For these, override `encode()` and `decode()` of `FileFormat`
instead of steps 2 and 3, and code the contents with a `SymbolCoder`. All but `xml` do this. `samba` does both.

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

### `dickens`

`dickens` is a series of novels by Charles Dickens, as plain text from Project Gutenberg.
`DickensFormat` rewrites the text before the core sees it:

- **`line_wrap`** joins the lines of each paragraph. `WrapCoder` codes where the line breaks
  were, and nearly all of them follow from the width of the lines.
- **`word_codes`** writes each word as its class and then which word of the class it is.
  `classifyWords()` finds the classes: words that occur in similar places, by the words before
  and after them. A capital at the start of a word becomes a mark before it.

`EnglishModel` adds contexts for the result: the latest words and their classes, sentences and
quotations.

### `mozilla`

`mozilla` is a tar of the Mozilla browser for Tru64 UNIX on the Alpha processor: programs and
libraries, zip archives, pictures and text. `MozillaFormat` takes it apart, including the zips
inside, and codes each kind of content in a stream of its own:

- **`CodeCoder`** codes machine code one instruction at a time, field by field. It keeps track
  of registers, jump targets, and which function or variable an address stands for.
- **`ObjectCoder`** codes the tables of a program. Hash tables follow from the names. The linker
  sorted the relocations with an old, unstable quicksort. `findLinkOrder()` searches for the
  order they had before, which is much easier to predict, and sorting again restores the file.
- **`InterfaceCoder`** codes type libraries, which tell scripts what methods the components have.
  `readTypeLibrary()` drops all positions, since they follow from the rest. `InterfaceIdCoder`
  finds most of the random-looking ids among the constants of the programs.
- **`PictureCoder`** codes GIF pictures as pixels. `packGif()` repeats the choices of the
  original encoder, so the same bytes come out.
- **`CharsetCoder`** codes the tables that convert between character sets. Most come in pairs
  that are inverse to each other, so the second one follows from the first.
- **`NameModel` and `TextModel`** add contexts for the names of C++ symbols and for text.

Some streams start with an example to learn from. For the names of symbols, `namesOfMethods()`
writes the methods of all interfaces the way a C++ compiler would. For the constants of programs,
`listWords()` collects the strings and words of the text. The data learns from the constants.

Anything that cannot be rebuilt exactly is coded as plain bytes.

### `mr`

`mr` is a scan of a head: a DICOM header, then 19 slices of 512 x 512 pixels. The core codes
the header. `SliceCoder` codes the pixels one by one:

- **`Scanner`** knows how the image was made. The scanner measures waves up to some frequency,
  and computes an image from them. That image is bent, because the magnets are not perfect, so
  the scanner takes each pixel from a slightly different place and interpolates. The header says
  where the patient was, and from that follows the place for each pixel.
- **`WaveForecaster`** forecasts a pixel as a weighted sum of 112 neighbors. The weights are not
  learned, but follow from the waves and the interpolation. There are three such forecasts, for
  weak to strong signals.
- **`LocalLeastSquares`** improves these forecasts with the weights that would have worked best
  nearby, and at the same place in earlier slices. Five of these run side by side, with 12 to 80
  neighbors.
- **`PixelNetwork`** is a small neural network that sees the neighbors, the forecasts, how wrong
  forecasts were nearby, and how the pixel was interpolated. It keeps learning from the pixels
  so far, in the background. Almost half of the scan is noise, where weighted sums are not
  enough.
- **`SplitModel`** blends all of these. A pixel is coded by splitting the range of possible
  values in two, again and again, where the network finds both sides about equally likely.

### `nci`

`nci` is a list of 8,964 molecules: atoms with their positions in a drawing, bonds, and
some catalog entries. `NciFormat` reads each record as a `Molecule` and `MoleculeCoder`
codes only what cannot be worked out:

- **`Skeleton`** has the atoms other than hydrogen, and how they are connected. Each atom is
  coded with its bonds to earlier ones. Hydrogens follow as a count per atom.
- **`LayoutCoder`** codes the drawing. Each atom has a place relative to one it is bonded to,
  picked from a list of shapes that is learned along the way.
- **`SmilesCoder`** codes the SMILES as a walk through the molecule: where it starts, and
  which way it turns at each branch. The text follows from that.
- **The rest** is the order of the bonds, catalog numbers, and a hash that looks random.

A record that is not exactly what `writeRecord()` would produce is coded as text.

### `ooffice`

`ooffice` is a Windows library from OpenOffice: 5 MB of x86 code, then data and tables.
`ProgramCoder` takes it apart and codes each part as what it means:

- **Instructions** are coded field by field: opcode, registers, then numbers. `Machine` follows
  what each register and stack slot holds, so the models know what is waiting to be used.
- **Calls** name a function instead of an address. Functions are numbered as they are first
  mentioned, and one that lies ahead gets its address when the code reaches it.
  `CandidateScorer` judges each function that may be called by features such as how recently
  it was used.
- **Jumps, stack variables and object fields** are picked in the same way from the places that
  make sense.
- **`CodeForecaster`** is a small neural network that reads the code as one long sequence and
  learns as it goes. The other models take its forecast into account.
- **Data** comes first, without its pointers. Those follow after the code, when the functions
  are known.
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
  It is most of what has to be stored. `TextModel` adds contexts for words.
- **`LayoutCoder`** codes how many lines each page has and where they end, going by how far the
  spaces in a line would have to stretch. It learns which pairs of letters are moved closer
  together or further apart.
- **Typesetting** gives the numbers. `justify()` stretches the spaces of a line as TeX did, and
  `Pen` repeats how pdfTeX rounded: each letter has a whole number of units as its width, and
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
  `PdfPage` predicts how far apart the words on a page are, from the widths of their letters.
- **Code pages** are lists of characters with their names. The names are looked up in the list
  of all characters that comes with Samba. `CodePageCoder` picks each character from those not
  used yet, by where it is relative to the last one, in Unicode and in other code pages.
- **Pictures** are GIF files, mostly gray screenshots that were scaled down to fit a page. Where
  possible, the compressor finds the sharp screenshot that a picture was made from:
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
- **`MotionModel`** predicts how a star moves from its place in the sky, type and brightness.

### `webster`

`webster` is Webster's Unabridged Dictionary of 1913, as a Project Gutenberg text with HTML-like
markup. `WebsterFormat` condenses it before the core sees it:

- **Line breaks** follow from the width of the lines, so `line_wrapping` codes only where they
  differ from what that predicts.
- **Markup**: frequent tags, tag pairs and character entities become single bytes
  (`markup_codes`).
- **Syllable marks** in headwords and derived words (`*`, `"`, `` ` ``) are taken out and coded by
  a model of their own that looks at the letters around them and at the headword before
  (`syllable_marks`).

`DictionaryModel` adds contexts for the text that is left. `EntryState` follows the element that
the text is in (headword, definition, quotation, etymology, and so on), the headword, the part of
speech, the subject such as "(Bot.)", and the language of the etymology. `SpellingGuide`
expects a word to be spelled like the headword, the headword before or the latest foreign
word, and `WordList` knows the next word in alphabetical order for a new headword.
`english_contexts` in the core follow the latest words, their stems and endings, and the letter
that came next the last time a word started the same way.

The text is long and much the same all through, so the model is set up for that: the mixers
slow down as the file goes on and as each set of weights is trained, every half byte may go in
any of 16 slots, and the contexts of words and long strings get twice the room.

### `x-ray`

`x-ray` is a scanned X-ray image with 12 bits per pixel, and most of what has to be stored is
noise. `ImageCoder` predicts each pixel, and how far off that may be, from those before it:

- **`Interference`** finds what the scanner added to the image: two faint waves that start anew
  in each row, a steady tone, and a pattern of columns. No single pixel shows them, but over a
  row they add up. Without them, the pixels are easier to predict.
- **`Stage`** improves an estimate of the pixel. Its experts learn from pixels nearby, from
  those of similar brightness, or with a small neural network, and it blends what they say. Four
  stages follow each other, and each sees the predictions of the earlier ones.
- **`SpreadModel`** predicts how strong the noise is, which depends on brightness.
- **`PixelCoder`** turns this into yes-or-no questions of about equal surprise, and mixes several
  distributions to predict the answers.

## Reproducibility

The decompressor must compute exactly the same floating-point numbers as the compressor.
All of them come from additions, multiplications, divisions, square roots, and fused
multiply-adds, which give the same result on every computer. `logistic.h` has a logarithm
and an exponential made of these, because those of the standard library may differ between
systems. The build keeps the compiler from fusing multiplications and additions by itself.

## Explainers

- `docs/architecture.html` shows the core and `xml`, with what each part predicted at real
  positions in the file.
- `docs/nci.html` shows how `nci` is compressed, and what each step was worth.
