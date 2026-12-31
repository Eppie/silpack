# Reading the silpack models

The [experiments](EXPERIMENTS.md) and the v0.2.0 walkthroughs use earlier source names. This guide follows a bit through the current code and gives the names to search for when reading those records.

## From a context to a coded bit

Start in [ContextMixingPredictor::predict](src/core/model/context_mixing_predictor.cpp). For an input byte beginning with `10`, the predictor has to estimate whether the third bit will be 1. It already knows the preceding bytes and the two bits of the prefix. The decoder can reproduce both.

1. A `Context` chooses which observations to count together. A `ContextPredictor` looks up bit statistics. A `MatchModel` tracks a matching suffix and proposes the next bit.
2. A [logistic mixer](src/core/model/mixer.cpp) combines the estimates. A `MixerContext` selects a set of weights. A context that predicts the bit and a context that selects the weights can use different information.
3. In [stretch_squash.h](src/core/model/stretch_squash.h), `stretch(p)` gives the natural log-odds, ln(p / (1 − p)). A probability of 0.75 gives about 1.099. The mixer adds weighted log-odds. `squash(x)` converts back to probability using the logistic sigmoid. Zero means an even split.
4. **Secondary symbol estimation (SSE)** calibrates a prediction using past outcomes in similar contexts. Each [adaptive probability map (APM)](src/core/model/adaptive_probability_map.h) selects a curve by context, interpolates between two of 33 points spaced evenly in log-odds, and updates those two points after seeing the bit. The byte predictor mixes the original estimate with the APM outputs.
5. [ForecastCalibration](src/core/model/forecast_calibration.h) can apply a further learned correction using, among other inputs, the probability mass remaining on bytes that start with `10`. [LogOddsCorrection](src/core/model/log_odds_correction.h) adds learned offsets for symbol features and the current prefix. These two classes use additive corrections. An APM stores a sampled curve.

The names follow the context mixing and SSE sections of Matt Mahoney’s [Data Compression Explained](https://mattmahoney.net/dc/dce.html). In processor discussions, SSE can also refer to x86 SIMD instructions. The Arm SME build option selects matrix operations.

| Earlier source | Current source | Meaning |
|---|---|---|
| `Probability`, `Predictor` | `BitProbability32`, `BitPredictor` | P(bit = 1) scaled by 2³² and the interface that supplies it |
| `BlendedPredictor`, `BlendedSymbolModel` | `ContextMixingPredictor`, `ContextMixingSymbolModel` | Byte stream or caller-specified symbol |
| `Aspect`, `aspects()`, `mainAspects()` | `MixerContext`, `firstLayerMixerContexts()`, `secondLayerMixerContexts()` | How each layer selects its weights |
| `aspects` in the symbol model | `mixerContextSizes`, `mixerContextIds` | Table dimensions at construction and current indices at prediction time |
| `Refiner`, `refinerContexts()` | `AdaptiveProbabilityMap`, `apmContexts()` | Probability calibration and extra contexts supplied by a format |
| `logit`, `logistic`, `toLogits` | `stretch`, `squash`, `stretchInPlace` | Binary probability transforms |
| `LearnedChance`, `ChanceTree` | `AdaptiveBitProbability`, `PrefixProbabilityTree` | Online bit estimate and a tree of prefix probability masses |
| `GuidedModel`, `Expectation` | `CdfSymbolModel`, `DiscreteDistribution` | Bit splits from a distribution. `probabilityBelow(x)` means P(X < x) |
| `Float4`, `Float8`, `Float16` | `Float32x4`, `Float32x8`, `Float32x16` | Number of 32-bit floating-point lanes |

## Neural predictors

[GruPredictor](src/core/model/gru_predictor.h) was `SequenceNetwork`. Its reset gate acts on the previous hidden state before the candidate projection. Its update gate weights the new candidate in `old + update * (candidate - old)`. Compare the gate convention in [Cho et al.](https://arxiv.org/pdf/1406.1078#page=3). Output heads learn immediately. Recurrent parameters use delayed Adam updates with truncated backpropagation through time (`bpttWindow`). `ReplayNetwork` revisits earlier examples. `WordPrefixPredictor` predicts from a word prefix. Their old names were `ReviewNetwork` and `PrefixNetwork`.

[DenseNetwork](src/core/model/dense_network.h) was `NeuralNet`. `AdamWTrainer` was `Trainer`. Dense training maintains a separate moving average of weights for prediction. `applySwish` uses [Swish](https://arxiv.org/abs/1710.05941) with β = 1.7. The input scores to `softmaxInPlace` are called logits. It caps the gap below the largest score before exponentiating. MR’s `applyRayleighPriorAndSoftmax` includes a noise prior. Its `scaledSoftsign` bounds pixel features.

## Where the format names differ

| File | Search for | What the name identifies |
|---|---|---|
| Dickens | `clusterWordsByExchange`, `DialogueCorrection` | Exchanges of word classes and adjustments for speech and narration |
| Mozilla | `AlphaInstructionCoder`, `EcoffLayout`, `FieldCompatibilityModel` | Alpha instructions, object sections and scoring possible register or offset fields |
| MR | `PixelForecast`, `ResidualHistogram` | Predicted pixel values and the distribution of their errors |
| NCI | `HeavyAtomGraph`, `MoleculeLayoutCoder` | Connectivity and molecular layout |
| Ooffice | `X86InstructionCoder`, `X86InstructionState`, `InstructionMatchModel` | x86 fields, instruction state and matches to earlier instruction sequences |
| OSDB | `TableParameters` | Generator states and address lengths, formerly `Recipe` |
| Reymont | `PdfLayoutCoder`, `ReymontTextModel` | PDF layout and the prose stream |
| Samba | `ScreenshotPixelCoder`, `PixelNeighborIndex` | Screenshot reconstruction and similar pixels. Mozilla uses `PalettePixelCoder` for GIF palette indices |
| SAO | `ProperMotionModel`, `DigitDistribution` | Stellar proper motion and rounding probabilities |
| Webster | `DictionaryForecast`, `WordCooccurrencePredictor` | Dictionary entries and co-occurrence evidence |
| XML | `XmlValueHistory` | Document values. The shared `ValueHistory` predicts symbols from features |
| X-ray | `NormalEquations`, `ResidualScaleModel`, `GaussianMixture` | Regression, uncertainty and the fitted error distribution |

The text parser for source code is `text::SourceCodeState`. The text helper `WordState` follows words, while Ooffice's `DataWordState` tracks 32-bit data words. The shared GIF reader exposes the LZW minimum code size separately from the decoded palette indices.

## Shared operations and local choices

* [SparseBitCorrection](src/core/text/sparse_bit_correction.h) accumulates feature weights in order and learns from the final bit error. Dickens supplies speech and punctuation features. Webster supplies tag and headword features. When two features use the same slot, each update sees the previous one's effect.
* [AdaGradWeight](src/core/model/adagrad.h) implements the common scalar update in Dickens, Webster, Mozilla, Ooffice and Samba. The initial sum of squares is a template parameter. The caller supplies the signed direction and learning rate.
* [nextLcg32](src/core/lcg32.h) advances a 32-bit linear congruential generator. Each model keeps its own seed and conversion from the generated integer.
* [Unsigned little-endian fields](src/core/little_endian.h) use byte offsets and caller-checked lengths. [Tar helpers](src/core/input/tar.h) expose both the original path field and its basename. Checksum preparation is common. Samba and Mozilla write different octal padding.
