# xmlpack

A lossless compressor for the `xml` file of the Silesia corpus, written from scratch in
C++20 with no dependencies. It round-trips any input, but only `xml` matters for design
decisions.

## Build and run

```
cmake -S . -B build && cmake --build build
ctest --test-dir build --output-on-failure

build/xmlpack c ../xml xml.xpk      # compress
build/xmlpack d xml.xpk xml.out     # decompress
```

## How it works

Every bit of the input is predicted from the bits before it, and the prediction drives a
binary arithmetic coder. The decompressor makes the same predictions, so it can undo the
coding. The compressed file is the original size (4 bytes) followed by the coded bits.

| File | Role |
|---|---|
| `main.cpp` | Command line and file I/O |
| `codec` | `compress()` and `decompress()` |
| `arithmetic_coder` | Turns bits and probabilities into bytes, and back |
| `predictor` | `Predictor` interface, and `makePredictor()`, which picks the one in use |
| `context_predictor` | Predicts from what followed the same context before, using a hashed table |
| `context.h`, `contexts/` | `Context` interface, and the contexts: what counts as "the same situation" |
| `adaptive_bit` | The learned probability stored in each table slot |
| `mixing_predictor` | Context mixing: blends several predictors with trained weights |
| `weight_selector.h` | Decides which set of weights the mixer uses for each byte |
| `tar.h`, `transforms.h` | Declarations for the planned stages below |

`makePredictor()` mixes nineteen contexts. Eight are the last 1, 2, 3, ... 8 bytes: short
ones have seen a lot but are vague, long ones are precise but often have little to go on.
Eight more read the XML through `XmlState`, a small parser:

| Context | Predicts from |
|---|---|
| `tagPosition` | The open element, the previous tag, and everything since the last bracket |
| `tagHistory` | The last four tags, ignoring the values between them |
| `closingTag` | The open element's name, inside closing tags only |
| `valueInField` | The field, the element around it, and the value so far |
| `repeatField` | The field's previous value, expecting it again |
| `repeatPreceding` | The value just before this one, expecting it again |
| `repeatRecent` | The field's latest value that fits what is written so far |
| `repeatPlayer` | The same baseball player's statistics in the other stats file |

The last three are `WordContext`s, for the text between tags: the current word so far,
alone or with the one or two words before it. They skip over tags, so they still know the
sentence at the start of a new line.

The mixer converts each prediction to a logit, adds them up using one weight each, and
converts back. After every bit it nudges the weights toward the inputs that were right.
Text, tags and attribute values each have their own set of weights, picked by
`XmlPartSelector`.

To add a context, implement `Context` and add it to the list in `makePredictor()`. For one
based on the XML, a function in `xml_context.cpp` is enough. Each context uses a 128 MB
table.

`docs/contexts.html` shows all nineteen contexts and the mix at real positions in `xml`.

## Planned stages

`xml` is a tar of 21 XML files. The functions in `tar.h` and `transforms.h` are declared
but have no implementation, and `codec.cpp` does not call them. The intended pipeline is:

```
compress:    parseTar -> preprocessMember (each) -> reorderMembers -> entropy coding
decompress:  entropy decoding -> restoreMemberOrder -> undoPreprocessMember (each) -> buildTar
```

Implementing it also needs a way to write the members into the coded stream, because
preprocessing makes their sizes differ from those in the tar headers. The member order
can be a constant in the code, since there is only one target file.
