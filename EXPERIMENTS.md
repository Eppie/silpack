# Silesia compression experiments, December 2026

This is a dated lab record of the work between v0.2.0 and v0.3.0. It describes trials in the order of the work, including ones that were set aside, and some names refer to the sources measured at the time. The [README](README.md) describes the code and its results.

The selected archives save **536,580 bytes** over v0.2.0. Their total is **18,972,095 bytes**. This is **27,905 bytes below 19 million**.

## Measurement

The size is the sum of twelve separate archive lengths in bytes, including headers, alignment and data needed to undo preprocessing. Each file must compress and decompress in at most 600 seconds per direction. Each new result below passed a byte comparison with the original. Elapsed times include file I/O on one Apple silicon Mac. Some local jobs overlapped. Measurements come from the individual builds that passed each test. The combined source also includes changes to other models, performance optimizations and additional input checks. The whole corpus has not been timed again at a single revision or tested on another architecture. Keep the matching source or executable with each archive because the archive format does not identify the model revision. Earlier version results in the main README apply to that release.

| File | v0.2.0 | Selected bytes | Saved | Encode (s) | Decode (s) |
| --- | ---: | ---: | ---: | ---: | ---: |
| `dickens` | 1,777,562 | 1,759,438 | 18,124 | 486.6 | 374.5 |
| `mozilla` | 3,919,142 | 3,674,461 | 244,681 | 490.5 | 490.8 |
| `mr` | 1,175,471 | 1,168,976 | 6,495 | 330.9 | 364.6 |
| `nci` | 143,639 | 142,924 | 715 | 21.0 | 21.2 |
| `ooffice` | 1,009,996 | 975,564 | 34,432 | 172.0 | 169.8 |
| `osdb` | 76 | 76 | 0 | 0.4 | 0.1 |
| `reymont` | 515,515 | 487,393 | 28,122 | 195.8 | 184.4 |
| `samba` | 1,445,737 | 1,376,596 | 69,141 | 462.9 | 374.4 |
| `sao` | 1,806,567 | 1,804,484 | 2,083 | 9.0 | 9.2 |
| `webster` | 4,110,151 | 3,980,385 | 129,766 | 475.4 | 490.2 |
| `x-ray` | 3,394,300 | 3,394,300 | 0 | 86.5 | 85.6 |
| `xml` | 210,519 | 207,498 | 3,021 | 117.8 | 132.9 |
| **Total** | **19,508,675** | **18,972,095** | **536,580** | | |

For a repeat test, build with the commands in the main README. For each source file named `input`, run `build/silpack c input input.xpk` in a fresh output location, then `build/silpack d input.xpk input.check`, and compare the original and decoded bytes. No models or dictionaries need to be downloaded. The experimental estimates below are separate from the archive totals. Each table entry above is counted once, even when several changes affected that file.

## Which observations led to the changes

### Calibrating probabilities

A whole-byte predictor can strongly favor one of the remaining possibilities after earlier bits have ruled out almost all its original probability. In that situation its confidence about the next bit may be misleading. Save the probability still assigned to the partially decoded byte, the disagreement between predictors and the final bit probability. Learn a correction to the final log odds after each bit. Both directions start with empty correction tables.

Replaying saved predictions for 290,000 positions reduced estimated coding cost by 390 bytes on Dickens and 178 on XML. A more aggressive learning rate cost 12 bytes on Dickens. A small network on top added only 21 bytes of savings on Dickens at the lower of two tested rates and lost 19 at the higher one. Retain the simpler tables.

A separate family of refiners implements secondary symbol estimation with adaptive probability maps. Each context selects a curve of 33 probability values at intervals of 0.75 log odds. The estimate interpolates between the two closest points. Training moves those two points toward the observed bit. Webster uses four general maps and five dictionary maps in its main text. Removing all nine cost about 40 estimated bytes in a 160,000-position sample after the subsequent calibration, and 166 before it. Dropping only the five dictionary maps was close to neutral early and lost about two bytes by 460,000 positions.

The difference between these two measurements suggested changing how the earlier predictors learn. Each first-layer mixer used to learn only from its own prediction. The new option uses a fraction of the error of the second layer, measured before the probability maps. With a quarter of its own error and three quarters of that common error the individual mixer still has a reason to learn independently. Sharing all the error cost 1,268 bytes in the same early sample. An independent option scales the learning rate down when many inputs are strong. This limits the change caused by a single mistake. On 460,000 Webster positions both options together with faster map updates recovered 524 estimated bytes before the final word correction.

For speed, stagger the beginnings of the calibration tables by 16 weights to keep simultaneous lookups from competing for the same cache locations. This saved 17–18% of calibration time on three alternating trials. All tested predictions were identical. Its effect on the entire Webster sample was smaller than the measurement noise.

Two code changes keep the same prediction rule. The last pending update of an adaptive probability map now remembers its row and column. The earlier code copied it by subtracting pointers into different rows. The revised calculation agreed with the old one on a million synthetic predictions, including periodic transfers to another worker. The second mixer layer always uses a constant learning rate. A direct update path gave the same output fingerprint on six pairs of two million steps and took 0.260 CPU seconds on average against 0.269. Shorter trials were inconclusive. This is a comparison of one layer only.

Several files predict the rest of a partly observed word from other words resembling it. More than half the bits in the Samba sample were so predictable that the correction had no vote. Checking the entire known prefix when the vote is needed avoids filtering the candidate list after every bit. Reusing identical parts of the gradient calculation also helps. Checks on 19,802,928 decisions, including alternate patterns of skipped votes, gave the same results. The isolated token stage was about 24% faster.

### Dickens

Of 31,724 double line breaks in the raw novel collection, only 62 stretches had at least five consecutive line breaks. These rare gaps make useful boundaries for learning the vocabulary of a passage. The word cache records how recently the same phrase led to the word and how often the word has appeared in the current passage. It also discounts candidates in the group for words used twice after the repeat.

A second recurrent network reads a different description of a word and reviews longer passages. It helps predict which *class* comes next, but barely helps choose a member of a class. That is why the cache is a separate part of the experiment. The second network saved 510 estimated bytes in 500,000 transformed bytes. Together with the cache and spelling review it saved 898 before calibration. On the complete file the improvement was smaller than a proportional extrapolation.

The 14 books use different conventions. *Bleak House* has 15,510 double quotes. *A Christmas Carol* uses 617 backticks. On two sets of excerpts, swapping the dominant conventions for quotes, dashes and sentence spacing saved 29 and 55 estimated bytes. Sorting by vocabulary alone lost 23 on one set and saved 62 on the other. Grouping all headers first saved only 58 before recording the boundaries. Keep the original order.

One other source of error was treating a word class, a word within a class and a literal spelling alike when combining predictions. In a replay of 140,000 transformed bytes, conditioning the corrections on this distinction, the preceding byte and the bits of the current byte saved an estimated 229 bytes. Only 74 came in the second half. With four bits per book to undo punctuation changes, the two changes together saved just 196 more bytes on the full archive. Across the first 785 line breaks, matching at the same line despite different stream lengths, about 8 estimated bytes came from punctuation and 228 from the correction. Later passages and overhead erased part of that early gain.

The classifier charges a penalty for making groups large, because ranking every word in a group takes time. Removing the penalty saved 14,363 bytes in class predictions on a simplified count model and lost 10,885 choosing individual words. A smaller penalty and nine passes through the vocabulary gave up a little of the net gain while reducing the number of comparisons. That choice saved 52, 12, 10 and 14 bytes with the full predictor on excerpts from four parts of the input. On the full collection this saved another 4,061 bytes, reaching 1,764,518.

Two optimizations helped pay for extra comparisons. The classifier now evaluates the logarithmic cost of common integer counts once and skips candidate pairs for absent neighbors. The same nine passes on the full vocabulary took 0.53 CPU seconds instead of 2.25, with all 29,919 class labels identical. Keeping long lists of associated words separate from the counters used on every comparison also helps. With that layout and skips for unused features, an isolated 200,000-choice test took 2.67 seconds instead of 3.20. It used fixed input probabilities and produced the same output fingerprint.

A more expensive way to tell the predictor what is coming is to transmit a word list for each block. Even an inexpensive indication of whether a word will occur cost 2,727 estimated bytes on three excerpts and recovered just 2,363. Counts gave more precise information but lost 977 bytes. All 36 combinations of block length, frequency range and version tested lost. Choosing among four local frequency estimates cost only two bits per block, but the best result on 254,763 transformed bytes saved less than five bytes after that charge. The cache already tracks recent use at three time scales.

Speech has a recognizable rhythm even when the words are different. Of 34,910 nonempty paragraphs, 17,883 begin with a double quote. There are 14,855 cases of a comma, question mark or exclamation mark followed by a closing quote, a space and a lowercase word. The most common following word accounts for 6,752 of them. Copying the recent attribution barely helped. Instead, learn how much to adjust each bit according to whether the text is inside a quote, a reporting clause, the opening of a paragraph or ordinary narration. Use frequencies at likely word starts and skip the ranks of word references.

On three development passages the new correction reduced 89,293 arithmetic bytes to 89,026. On two different passages it reduced 48,651 to 48,506. Sharing half the second layer's error, without input normalization, saved another 46 arithmetic bytes on the first set. With both changes the complete collection saved 5,080 more bytes, reaching 1,759,438.

### Ooffice

Additional register-role hints in the instruction network cost 188 extra bytes in a test covering 250,000 instruction steps. The model already has a separate scorer for possible registers and addresses. Instead, compare how strongly that scorer's individual features agree with its joint score. Correcting an existing whole-field forecast saved 1,518 estimated bytes in the same test. Extending the correction to candidate scores saved 864 more. The test counts only the instrumented fields, so the full DLL is the reference for the size change.

The first change took the DLL to 998,081 bytes. A second experiment targeted pairs of functions that implement similar operations using different registers. Of the first 1,078 complete functions, only 520 of the 42,570 measured bytes came from whole functions with repeated operation sequences. A match can begin and end inside a function, so compare shorter runs instead. Over the last 48 aligned instructions, track which registers correspond and how much the stack offsets moved. Use the resulting guess only while its bits agree with the field being read. The first 100,000 steps cost 68,727 bytes instead of 69,360 in an isolated test. The complete second change saved another 9,362 bytes.

A second, smaller network that looks farther back saved only 71 bytes in 80,000 steps, adding about two CPU seconds. An alternative was to improve the estimate of when a match is reliable. For the same score, a short exact match can be more useful than a long inexact one. Notice whether the last three instructions match, how far the winner was ahead of the next choice, which registers changed and how many earlier fields of the current instruction were correct. Updating these clues together saved an estimated 270 bytes in 100,000 steps. The actual coder went from 57,115 to 56,888 bytes in 80,000 steps with almost unchanged CPU time. On the complete DLL the change saved another 3,520 bytes.

Looking again at the earlier x86 predictor revealed two losses of information. It consulted the runner-up's score but ignored its proposed value. It also retained only the last byte when a field appeared more than once in an instruction. This could give a low byte as the guess for every byte of a displacement. Keep the positions separate. When candidates disagree, let the remaining ones vote even after the first wrong bit of the leading candidate. The two 80,000-step tests saved 314 and 536 arithmetic bytes respectively. The second started at an independently chosen function boundary much later in the code.

On fields with a separate forecast or candidate scorer, try partial feedback with normalization. Giving equal weight to the individual and combined errors beat giving the combined error three quarters of the weight by 28 bytes on each of two screens. With the new matching rules this reduced the full DLL from 985,199 to 975,564 bytes. The separate tests overlap, so the full saving of 9,635 bytes counts them together. The same rule reaches the Mozilla interface ID stream. In isolation the 1,947 IDs in 135 libraries used 3,514 bytes, down from 3,531. Both versions reproduced them exactly.

### SAO

Reversing the stars' measured motions reveals concentrations on coarser historical grids. Around −56° declination the two sides favor observations about four and twelve years before 1950. Use coarse dates to initialize the distribution of observation years and refine dates and offsets from earlier records. Separate the error patterns from the 1900 and 1950 reference frames. Brightness and spectral class help estimate when a star follows the coarser grid.

The two motion predictors still tended to make errors in the same direction on nearby stars. Estimate how far off-center the decoded value is in its predicted distribution and whether it falls near the tails. Correct the following predictions using errors from nearby stars. A wider neighborhood helped motion but hurt spectral digits. The selected digit and motion models together predicted the size of the resulting archive to the byte.

Other attempts to predict magnitude from companion flags, local density, hour and latitude added 1 to 155 bytes over three 54,000-star samples. A shorter history to estimate the gap between angles produced changes of a few bytes in both directions. Staging grid updates in a separate array saved about 0.02 CPU seconds on 23,500 records. These changes were left out.

### Mozilla

Compiled Alpha instructions account for about half of the baseline archive. The earlier uncommitted experiments used class names, method names, parameter types and approximate argument counts from symbol names to predict similar procedures across classes. They added history of complete field values and a nonlinear score for each possible register. On 300,000 instructions this combination reduced estimated cost from 109,446.4 to 107,547.7 bytes, a saving of 1,898.7.

The new experiments targeted repeated instruction shapes. One filler word occurred 353,809 times and a return form occurred 106,047 times. Special operation codes stand for those forms, with escapes for the original uses of the codes. Other tags imply common operands of stack loads, stores, moves and branches. Tracking previously used stack slots helped because stack accesses accounted for about 20,855 of 46,000 low-byte costs in a prefix trace. Approximate matches across procedures can now suggest continuations even when registers differ. A separate experiment exposing more register allocation state to wider networks had cost an extra 120 bytes and was dropped.

At the same 200,000-instruction checkpoint the released, earlier and first integrated versions cost 71,099, 69,979 and 68,385 estimated bytes. The complete archive also includes earlier experiments with text identifiers and byte positions in aligned arrays. The full saving cannot be attributed to a single predictor. A round trip including reserved operation codes and the regression tests for renamed variables preceded the full test.

Reading the individual payloads in the full archives explains where the first 137,660 bytes went. The instruction stream saved 118,714 bytes, text saved 14,029, constants saved 2,830, initialized data saved 1,913 and interface IDs saved 174. The next two trials saved another 16,513 and 9,405, both entirely in the instruction stream. The following confidence and token changes saved 8,687 bytes in code and 5,566 in text.

The first full version reached 3,781,482 bytes. Its alignment could recognize a match across changed registers but still guess the old register. Mapping registers and displacements through the matching instructions, as in the parallel x86 experiment, saved 422 estimated bytes over 100,000 instructions. Extrapolation suggested another 23–26 KB. The complete improvement was 16,513 bytes.

There were 176 entirely duplicated GIF frames, totaling 114,052 pixels. Four repeated animations cost just 44 bytes in the picture model after costing 1,158 on first appearance. The existing model already captures these repetitions. A separate 390 by 261 embedded picture shared no textured 4 by 4 or 8 by 8 patches with the GIFs at reduced color precision. Replacing it with indexed pixels saved just 539 bytes in isolation.

Allowing the compiler to move a few operations ahead gave a further lead. A second match can use the next six operations in a different order, recording which have been used. Reuse the register assignments learned from the matching pairs. A larger pool of alternative guesses cost an extra four to five bytes on two 80,000-instruction samples. The six-operation window saved 56 and 27 before carrying register changes, and 244 and 122 with the final predictor. A separate arithmetic round trip on 46,524 instructions from ten libraries and 358 synthetic cases saved 159 bytes. That change reduced the entire archive by a further 9,405 bytes to 3,755,564.

Increasing the minimum error required to update the register model cut a short test from 7.04 to 6.51 CPU seconds but cost 366 bytes in 40,000 instructions. Keep those updates. Compute each shared learning increment once and bound the updated weights in vectors. A sample of register and offset learning went from 0.532 to 0.420 CPU seconds and preserved the fingerprint of every tested probability.

When several older procedures match, the margin between the best two and agreement between their suggested operands help estimate reliability. Also record whether earlier fields matched, how much was spent on them and whether a change in registers helped. For the operation itself only previous operations are known. For operands use the operation just decoded. On two samples of 80,000 instructions, pooling these estimates with corrections specific to the operation saved an estimated 174 and 125 bytes. An arithmetic round trip in smaller libraries went from 20,992 bytes to 20,838 and took about 2% longer.

A separate opportunity was in the packaged scripts and markup. The archive describes 4.33 MB of JavaScript and 1.78 MB of XUL. Samba's name predictor can learn their conventions even with a different starting forecast. On 431,415 bytes from six types of text the stream fell from 37,806 to 37,369. All six improved, with 136 bytes saved on JavaScript and 114 on XUL. A separate 18-file sample saved 156 bytes on 10,556. The regular Samba learning rate worked well. Doubling it only saved a further 16 estimated bytes in the first sample. Together, the two changes reduced the complete Mozilla archive by a further 14,253 bytes.

The linker also puts related kinds of addresses in a predictable order. Knowing a class and its preceding addresses often predicts the pointer to a type record or destructor. A hit flag can replace that address, leaving misses to the old model. Reproducing the original order required resolving 37 duplicate records. The change saved 13,379 bytes on the actual linkage streams. Other spare fields often retain fragments of earlier data, and longer histories for those fields saved 4,616 bytes.

Character maps in different scripts can have the same characters in different grids. Some Chinese maps reuse many of the same entries, while the two Korean blocks assign complementary sets of syllables in increasing order. Send the relationship, missing values and exceptions where this is smaller. Some inverse maps can be reconstructed from a prior forward map. Others have increasing source and target coordinates that can be represented by differences. The isolated tables went from 82,135 to 61,294 bytes. The combined test with the linker changes produced a 3,702,475-byte archive.

Comparing the complete archives before and after the linker and character table work attributes the 38,836-byte reduction to three streams. Character tables saved 20,841, pointers saved 14,725, and symbol records saved 3,270. The payloads of the remaining streams were byte-identical.

The linker emits several kinds of symbol for each class. A class name can recur far from its last occurrence, yet the same sequence of classes often repeats when the linker gets to a different kind of symbol. Predict the next class from earlier traversals. Keeping five guesses instead of 61 gave up about 227 estimated bytes in a name sample, with a smaller search. On the complete names component the first version of this change reduced 203,273 arithmetic bytes to 197,831.

The font library had both short integers and runs of 72-byte records with the high bits of floating-point numbers. Many of the latter records contained exact integers for a character width and four bounding-box coordinates. Convert those rows to the layout already present in compact tables. Keep a character code as well, for 13 bytes per row, plus descriptors for each selected table. Accept only a byte-exact inverse. The initialized data stream with the earlier constant data as training input shrank by 6,174 bytes including the descriptors. On the font library alone, the smaller representation cut encoding CPU from 5.27 to 1.77 seconds.

The instruction component accounted for about half the archive. Its field models have their own mixer layers, allowing the same feedback experiment as for text. Two disjoint tests covering 82,020 real instruction words saved 247 bytes with half feedback and normalization. Three quarters worked almost as well. In a separate test the names preferred three quarters without normalization. The binary streams benefited from combining normalization with calibration. These changes can interact with the transforms. The whole archive saved another 28,014 bytes to reach 3,674,461.

Measuring each payload inside this last archive assigns 5,948 bytes of the saving to Alpha instructions, 3,878 to text, 7,976 to symbol names, 1,716 to constants, 8,479 to initialized data and 17 to interface IDs. The names and data figures already include the effects of the other training changes. Adding the earlier isolated numbers would count part of the improvement twice. The other stream lengths stayed the same.

The earlier 14–18 kB projection for instructions alone was optimistic. The test windows cost 0.422 bytes per instruction word before the change, against 0.319 for the full stream. They also started with empty histories. The saving in one set of checkpoints fell from 5.53 bytes per thousand words at the start to 2.36, then 1.32. The full stream saved 0.98 bytes per thousand words. For future instruction trials, measure the change at several checkpoints in one continuous history and include larger libraries.

### X-ray

A hypothesis about detector-specific quantization would predict abnormally frequent or absent low bits within a column. The chi-square per degree of freedom was 1.006 for residues modulo 16, near the expectation under a uniform distribution. A second test tracked the interval assigned to each pixel by the final probability distribution on two 240-row strips. Errors in the tails clustered along a diagonal boundary in one strip but rarely did so in the other. A residual at four times a known scanner frequency yielded only about two estimated bytes in the first strip and less than one in the other. Keep the existing model.

Within individual detector columns, a preference for particular low bits could also vary with brightness and cancel out across the whole image. I tested that idea by learning the frequency of even and odd values in each brightness range from alternating rows. The largest estimated improvement on the other rows was below two bytes.

A second calibration test used four polynomials to describe errors in brightness and spread, then chose weights based on local gradients and earlier errors. It gained 23 and 12 estimated bytes across two strips, each with 425,600 scored pixels after skipping the first 16 rows. Raising the learning rate lost 29 bytes in the second strip. The complete archive for X-ray is byte-identical to the release.

### NCI

Large negative jumps in the second serial number on molecular records suggested interleaved lists. Comparing against the nearer of the last two serials separated the 8,964 records into two increasing series. In the smaller one, the change matches the change in the first catalog number in 546 of 657 records. Send a series flag and use that change as the prediction for the second series. This reduced the serial field from 5,699 to 4,984 bytes in isolation, accounting for the entire saving in the full file.

A different trial found that 98.7% of repeated local bond arrangements had matching final coordinates. Explicitly copying those groups still cost a byte on 1,437 records because the model already predicted them well. Copying complete leading drawings saved only 51 bytes there. The archive keeps the original layout prediction.

### OSDB

The release already stores just the state needed to regenerate the table. The complete file still costs 76 bytes and yields the same archive.

### Webster

The first letter of a word accounted for roughly a third of coding cost on an early trace. The frequent grammatical words often compete across many different letters. Use up to 28 otherwise unused control bytes for frequent words with a following space. Transmit their spellings in the archive. Feed their expanded spellings into the grammatical state so the next word still sees its real neighbors. On an early test, hiding those spellings cost 338 more bytes than exposing them. Extending the table to 80 words required escapes and made the coding estimate worse.

Headings often appear in definitions with a prefix removed or an ending altered. A predictor learns these changes after seeing the complete words. It saved another 184 bytes in an 810,000-byte test. In contrast, widening the topic graph to 2,048 links improved the topic predictor by nearly 19,000 estimated bytes after 400,000 steps but improved the final mixture by only 27 bytes over the full test. That version was dropped.

The earlier work on parallel training gave spelling continuations a consistent numbering across workers. Each section now records additions during a block and imports the additions in file order at the end. This makes it possible to average the same output weights across the six workers. More recent observations also get extra weight when updating the input representation of a word. This saved 48 estimated bytes on a 300,000-byte mixed test. Scoring every letter using both a dedicated and a shared row gave only 20 additional bytes of savings on top of that. Omit the extra row.

Reciprocal references and neighboring definitions looked useful in raw counts. Yet a trace with 1,202 reciprocal references gave just 12 bytes of estimated improvement in the mixture. A separate capitalization stream saved 372 bytes at initials but cost 167 elsewhere and 375 for the flags. Both ideas were dropped.

A larger apparent opportunity came from learning the Dickens word groups across all Webster sections. Waiting until each word's fourth use to send its group gave an estimated 144,532 bytes of savings in isolation and would cost about 28,129 bytes for the group numbers. When the predictor already knew recent words, punctuation and document position, the gross gain fell to 23,107. An earlier combined model on 380,000 positions saved only 151 at a cost of 1,386 bytes in labels. Keep the online grouping.

A neural forecast over 384 words as well as initial letters gained only 26 bytes on 540,000 positions, at roughly 11% more CPU cost. Disabling spelling review cut CPU use by 20% on the initial 300,000 positions but added 44 bytes there. The review ends partway through the file, so its full cost differs. Keep the review. Cache topic weights and initial letters together and partition candidates by their first letter. An isolated topic test over seven million positions fell from 4.34 to 2.93 CPU seconds. The new and old predictions also matched through section copies and imports, including one split in the middle of a word.

Samba's name and token correction also recognized useful patterns in the dictionary. The best short version averaged the ordinary and corrected probabilities for coding, while each predictor learned independently. It saved 128 estimated bytes in the first 240,000 positions, counting only the 229,929 positions actually transmitted in this stream. Two later 110,000-position excerpts saved 69 and 16 arithmetic bytes. Earlier letters in other parallel sections may still be unknown, so each section has its own correction and sees only its own bytes. Previously transmitted headings train both predictors without being coded again. The relative usefulness of its six byte forecasts changes between new words, ongoing spellings, etymology and markup. The next calibration considers this role as well as the letter position and the confidence of each forecast. Together these changes brought the complete archive to 4,010,206 bytes, 9,488 below the preceding version.

Heading spellings are roughly alphabetical. Treat the order as a preference because inflections, alternate spellings and exceptional entries can go backwards. On about 96% of the spelling stream, calibrating by position saved 1,221 bytes. Adding a soft preference for expected letters and allowing for jumps across letters brought that to 1,683. This cost some bytes on perfect repeats, but helped especially where the new spelling first departed from the previous one.

Sorting definitions by morphological family weakened the alphabetical sequence. Two sample windows lost 16 and saved four bytes respectively. Instead, correct the prediction at the beginning of a field using the preceding tag and properties of the heading. Copy the learned weights into each section after the shared prefix while leaving local positions private. This saved 489 bytes across four replay windows. The more aggressive learning rate lost about 48 estimated bytes in the last test.

With normalized feedback and faster map updates as well, a live body test fell from 21,845 to 21,703 bytes on 90,112 positions. Both versions restored all the bytes. The extra work raised paired section CPU by 2.9%, which put the previous slower full-file timing close to the cutoff. Run this larger version by itself. The complete archive saved 29,821 bytes, reaching 3,980,385.

Reading the complete spelling streams together confirmed all 9,081,152 transmitted headword bits. Relative to the old predictions, the first calibration saved about 957 ideal bytes and the position of the letter saved another 336. The soft alphabetical preference accounted for about 508 more. We measured the actual lengths of the six sections separately. Together they saved 28,022 bytes. The remaining 1,799 came from the outer stream, including headwords and framing. The six sections account for 94.0% of this step. Their individual changes in training and correction were tested together.

### Samba

New identifiers in source code often contain familiar pieces. Split them on underscores and letter-case changes, then track their spelling separately from the pattern of punctuation, digits, case and whitespace. In a 918,985-byte test this model, with adjustments to the name predictor and learning rate, saved 2,114 bytes. Punctuation saved 1,041 bytes and whitespace saved 354. New code identifiers saved 218 bytes, while repeated names with underscores cost 12 extra. Copying longer portions of similar lines offered only another seven estimated bytes in a probability replay.

The previous unmerged image experiment grouped candidate colors by the order of the nearby shades, edge type and how closely they matched the neighboring pixels. The earlier measurements put this at 177,966 bytes for images, down from 190,026. Adding a recurrent predictor and wider tables reached 176,122 on the existing screenshot cache. Those changes were tested together. We set them aside to try a simpler property of the diagrams.

Many intermediate shades in the diagrams are approximately multiples of a sixteenth of the local bright color. In two figures, roughly 83% of pixels differing from both upper and left neighbors were exact multiples after rounding. Learn how many of 16 samples are bright, then model small rounding errors and other shades. On 13 selected images this reduced the color-and-edge model from 54,657 to 53,752 bytes. That comparison excludes the recurrent predictor. Trying alternative sampling grids recovered several additional screenshots, but reconstructing uncertain letters limited the gain. We set aside the first version of that solver and later revisited the console images.

The packaging files suggested another way to exploit repeats. A path through files with similar content saved 259 bytes in the actual model, of which 239 were needed to record the order. On manual chapters the corresponding order cost at least 94 extra. Putting the combined manual last saved 336 on a subset, even though that manual itself became 21,560 bytes cheaper. Most of the cost simply moved to the individual chapters. The archive retains the previous member order.

In another 737 KB sample, new compounds made from familiar pieces still cost 5.5 KB. A later experiment learned six lists of possible next bytes from name fragments, nearby tokens and spelling conventions. Two additional lists suggest how a sequence of four, eight or twelve earlier tokens might continue, both literally and with names changed to match the current code. Keeping the separator following a repeated argument helped. Compared with eight lists, ten saved 22 more estimated bytes and twelve saved 19 more.

The eight lists saved 703 bytes on the original 1.42 MB trace using the arithmetic coder. Four separate extracts totaling 620,763 bytes went from 61,825 to 61,456. The gains were 71 on a manual, 57 on a packaging script, 143 on RPC client code and 98 on account database code. Decode CPU rose from 27.36 to 28.17 seconds on these extracts. The complete archive saved another 5,291 bytes.

Earlier access to header files could help spell an identifier the first time it appears in a source file. On a trace with the header names supplied, the estimated saving was 2,699 bytes. Putting headers first in three tests saved about 5,867 bytes on the code, but the headers cost about 5,703 more. The actual three archives saved 165 bytes in total. A fourth test without closely matched headers saved one byte. Adding a separate spelling index at a weight of 2% cost 62 extra bytes in the earlier samples. Keep the original order.

The manual pages are repeated in several formats. The roff versions cost roughly twice as much as HTML in the earlier measurements. Keep one page as a source for the header style. Render the related DocBook pages, then send edits for all differences. Favor long matches before short ones because bullet prefixes can make a short match line up with the wrong item. The 414,652 remaining bytes of roff took 465 bytes of edit scripts before coding. This removed 414,187 bytes of work for the main model. The old attribution suggested about 6,283 compressed bytes of opportunity, including an allowance for headers. The new version can change how the model learns on subsequent text.

Three more screenshots could be recovered from their sampling grids. The existing solver assumed each group of four samples touched at most two source cells. At the console scale some groups take one, two and one samples from three cells. Search for that pattern after the narrower solver fails. Repeated 10 by 18 character masks in the recovered console can also repair ambiguities. These masks come from each image as it is processed. Of 34 unsolved images screened, only a dialog and two consoles qualified. With the existing mask, grid and correction costs, the three GIFs together fell from 15,258 to 9,850 bytes. The previous decoder restored all three.

Two character tables also had complementary sets. One extension lists the 14,139 ideographs left out of a base with 6,763 characters. Another table splits all 11,172 Hangul syllables into two sorted lists. Predict membership using an earlier character table in the first case and syllable components in the second. A Japanese extension had 1,512 descents, so the same shortcut would fail. The arithmetic test saved 1,690 bytes and decoded all 66,354 entries correctly against an untouched copy.

Separately, a literal line identical to a compressed run marker broke the old decoder on a synthetic tar. Assign it an empty run. The corpus had no such literal markers.

Condition the text correction on the token length and kind of source. Together with feedback and normalization this reduced a 140,000-byte sample from 18,366 to 18,154 bytes. A separate token optimization preserved every probability tested.

A later identifier test used several preceding words to vote on a likely identifier once its first letter was known. Many correct guesses were already very cheap, and separators cost extra. On the same sample that additional idea saved only two arithmetic bytes, far short of the 93 sought. Leave it out.

The complete archive separates text, code pages and GIFs. Including all regeneration data, the selected changes saved another 21,036 bytes to reach 1,376,596. In the first round the text stream saved 27,160 bytes and GIFs saved 15,654. The next 5,291 came entirely from text. In the last round, text including manual edits saved 14,368 bytes, GIFs saved 5,008 and code pages saved 1,690. The outer stream grew by 30 bytes. The three-image test therefore overstated the gain in the actual GIF stream by 400 bytes. The cost of the two console images in the old picture model changed by 183 bytes just by placing the dialog before them. Earlier images change what is known at the next one. Successfully reconstructed pixels also change the later training data. These tests show why the isolated estimate can differ, but cannot assign the entire difference to either cause. The code-page estimate held exactly. The manual edits affect the same stream as the text modeling changes, so their effects cannot be separated by these figures.

### Embedded images and fonts

Three JPEG images in Mozilla occupy 60,598 raw bytes. A comparison using the local JPEG XL tools reconstructed each JPEG exactly and used 46,364 bytes. However, silpack's existing model already assigns the three images a combined cost of about 43,652 bytes. One JPEG has a 24 KB Photoshop application segment that compresses well. Only the background image improved in the comparison, by 1,423 bytes before integration overhead. Keep the current handling. No external codec is needed in the program.

The embedded Type 1 font programs in Reymont are a different case. A separate experiment shared by the user suggested unpacking the standard font representation. The six programs occur intact in the PDF frame, with 716 length-delimited subroutines and glyph programs. The decoder uses their existing length fields. It reproduces the inner programs before restoring each outer stream. See the [Adobe Type 1 Font Format specification](https://adobe-type-tools.github.io/font-tech-notes/pdfs/T1_SPEC.pdf), chapter 7.

The original frame takes 43,872 bytes in an isolated test. Exposing the outer font programs reduces that to 27,095 bytes and exposing the character programs as well gives 18,642. Separating numbers from drawing commands saved only 96 more bytes before metadata. Use the in-place version. Samba's five embedded fonts are compact Type1C streams and already cost just 1,003 bytes together in an earlier trace.

### Reymont prose

After processing a window of words, revisit two earlier windows in a separate recurrent state. Every letter of each word is already known to the decoder. This allowed training on the spelling as well as the first letter. On 200,000 characters the combined forecast saved 89.7 bytes compared with calibration alone. Lowering the learning rate alone saved 4.8. The spelling predictor considered by itself lost about 2,058 bytes, so its separate score would have led to a different decision. The full archive test combines the font, prose and calibration changes.

Using the 31 unused byte codes for frequent words and a following space removed 177,347 of 1,917,598 steps from the text. Two excerpts totaling 80,060 bytes took 12.98 CPU seconds instead of 14.31. The substituted words saved 121 estimated bytes but the surrounding text lost 101 as fewer letters were available to learn from. The 92-byte dictionary outweighed the difference on the sample. Leave these codes out. Indexing recent words by initial letter gave exact predictions on the whole text and saved about 0.2 seconds in that component.

The beginning of a Polish word and its inflected ending draw on different evidence. Use four states for zero, one, two and at least three letters already seen. In three 50,000-character spans this reduced the arithmetic stream from 45,512 to 45,377 bytes. Extra splits for dialogue and recent use each gave slightly less. The common error with normalization saved about 40 estimated bytes in a separate 140,000-position trial. With both changes the complete file went from 489,346 to 487,393 bytes.

### XML

The two baseball documents contain the same 1,226 players. After trimming spaces, all 23,942 selected fields match at the same player index. The second document already specifies the target field order. Use that order to select children of each player in the first document. Skip two additional fields for pitchers. Replace a player with a marker only when the complete regenerated record matches byte for byte. A changed value or a preexisting marker leaves that document literal.

On 300 records, substituting short aliases for the first document's field names cost 4 to 37 extra bytes, depending on how the tags ended. The names help the model predict numeric values. Retain the original opening tags and give the repeated end tag the short form `</>`. That saved 18.5 estimated bytes on the same sample. The decoder restores the names before regenerating the second document. Similar changes to other types of XML were less useful. Replacing tag names with ordinals in sample proof and typed assembly trees cost an extra 167 and 401 bytes.

The typed assembly documents contain many empty pairs such as `<Eax></Eax>`. On 165,000 bytes, shortening those to `<Eax/>` cost approximately 1.6 extra bytes while allowing a shorter stream. Check the inverse before accepting each member. Across the full input, the three transforms eliminate 1,004,032 bytes of input to the predictor, saving 8,032,256 bit predictions. The original header spelling and padding survive the shortening because only complete 512-byte blocks are removed. The measured archive size includes all flags and lengths.

With 160 records from each baseball document and excerpts of the three assembly documents, alternating two measurements of each version on one CPU gave 6.17 seconds before and 3.94 seconds after. The full XML archive with calibration alone was 209,663 bytes in 137.2 seconds encoding and 144.5 decoding. After these three changes it was 208,855 bytes in 112.1 and 108.3 seconds. Other work on the same computer varied, so the paired CPU comparison is better evidence of the speed gain on those documents.

The TPC generator also knows the number and order of line items in 150 orders, as well as the numbers of the categorical choices. This makes it possible to generate all 254,049 bytes of the orders using just 18 label spellings sent in order of first use. Leave the member intact if even a space in the rendered data differs. A separate cold-start test with the label list took 1.25 CPU seconds versus 6.52 with the orders in full. The final archive saved a further 148 bytes. All the XML shortcuts together skip 1,257,472 bytes of predictor input. Full wall times for this last version were higher than in the preceding trial under different loads.

One more distinction was whether the next unknown byte belongs to a name, an attribute or the prose between tags. In prose use position in the word instead. This correction saved 112 estimated bytes in an early test and reduced the complete file by another 323 bytes to 208,384.

Sharing three quarters of the second layer's error with the first and normalizing the update saved 195 estimated bytes on 220,000 positions. Sharing alone saved 132 and normalization alone saved 107. Their effects overlap. The full archive measured 207,498 bytes, another 886 saved. This run took 117.8 seconds to compress and 132.9 to decompress.

### MR

Pixel noise in the dark regions is correlated with nearby pixels. Compare it with simulated scanner output. The first horizontal and vertical correlations were 0.551 and 0.491 on the real image and 0.548 and 0.478 in the simulation. To learn longer relationships, try larger simulated tiles while preserving the number of pixels in each lesson. The larger tiles gave a small improvement in prediction. Spending the same time on more lessons using the original tiles worked better. This comparison was made early in training, so the full archive test measures whether the improvement continues at larger scale.

The wave model assumes the signal has the same strength in all directions. At an edge it varies more quickly across the edge than along it. Use gradients in earlier rows to combine six directional estimates. Include the existing local fits when judging that proposal. Without them the estimated opportunity was 10,474 bytes. With three of them, a revised predictor improved 53 of 64 held-back patches and suggested 2,426 bytes before the final neural mixture. Directly looking for the best shift from the previous slice suggested just 126 bytes. The complete trial combined the directional wave model with 52,000 simulated lessons, up from 14,500. It saved 6,495 bytes in total. That measurement cannot separate the effects of the two changes.

We also tried coding actual image samples in four passes. Send the upper left of every two by two square first, then its other three corners in separate passes. This lets later sites use pixels on both sides. The first pass costs bytes and forms part of the candidate payload. A regression test favored the new order by 0.188 bits per pixel on MR and 0.019 on X-ray. A closer MR approximation with the scanner model still predicted a benefit of 0.077 bits per pixel. In six smaller crops with the local fits and trained probability model, every one lost. Arithmetic payloads totaled 31,898 bytes against 31,165 in raster order. The small independent passes had less training data. Keep raster order.

## Optional matrix acceleration

On this Mac the model trains on many examples with the same layer weights. An Arm SME implementation processes whole tiles of examples and outputs while preserving the order of the fused multiply-adds for each weight. It checks for the required processor feature and a streaming vector length of 16 floats. The portable implementation handles other cases. Enable the optional code with `-DSILPACK_SME=ON` when configuring CMake on a supported Apple silicon Mac. The default is off.

Changing the loop blocking alone made a training sample slower by 3–5%. The matrix version cut the mean time for 24 MR lessons on twelve workers from 0.174 seconds to 0.115. All 2,059,728 checked values matched. A single worker also benefited on batches for X-ray calibration, SAO motion and MR pixel prediction. In a separate full SAO test the accelerated encoder reproduced the archive exactly in 7.664 seconds. It decoded the earlier archive in 7.850 seconds. The accelerated decoder restored all MR bytes from the original trial archive in 297.749 seconds, compared with 364.582 earlier. On the existing X-ray archive it took 74.310 seconds, compared with 85.578. The loads on the computer varied between these runs. These changes in elapsed time cannot be attributed entirely to the matrix code.

The recurrent predictors need to process one observation at a time. During training the model can collect the error vectors for up to 128 steps before adding their contributions to a matrix of gradients. This gave the same forecasts and weights on the tested shapes. On single-worker excerpts, encoding and decoding 47,996 Dickens bytes took 5.43 and 5.50 CPU seconds before and 4.93 and 4.84 after. For 48,000 Samba bytes the change was from 4.01 and 4.10 to 3.69 and 3.99. Both pairs of builds produced identical archives and decoded each other's output. These measurements include setup and do not establish full parallel speedups. The optimization does not change the compression model and receives no credit in the size total.

## Executable size on Apple silicon

The project has two optional packaging targets, described in [the build instructions](README.md). These numbers include the complete executable, Mach-O padding and its local signature. The archive totals above count only the twelve archives. All codecs use the same input and output rules. The standalone program contains no saved training state and needs no extra corpus file at decode time.

The first step was to measure how much of the ordinary 3,261,064-byte Release executable went to symbol information, exports and signature space. Reducing these brought the packaged executable down to 2,452,992 bytes. Repeated C++ container and callback implementations were the next opportunity. The array, hash table and callback changes share allocation and dispatch code while keeping frequently exercised paths typed. The first array port ran slower when it invoked a callback to initialize each element, so the retained version lets the compiler initialize many elements at once. A custom string with heap storage lost time on short words and filenames. Keeping the system string and borrowing views only for comparisons worked better.

| Revision | Change | Signed bytes with SME |
| --- | --- | ---: |
| 06a0fda | First compact baseline | 2,452,992 |
| 45d3fa3 | Arrays, hash tables and callbacks | 2,147,600 |
| b3cf000 | Generate SAO position tables on first use | 1,983,440 |
| 76334f6 | Shared workers, sorting, constants, I/O and initialization | 1,850,032 |
| 070f724 | First standalone small executable | 997,856 |
| 9f89e10 | Limit additional inlining during the final link | 965,168 |
| 059b0f4 | Share probability preparation and GRU steps | 948,752 |
| 486258c | MR training loops and direct error reporting | 931,072 |
| ce465ac | Mozilla tables, Webster ranking and NCI ordering | 914,352 |
| 7d71d1c | Keep frequently executed loops intact while sharing repeated instructions | 897,936 |
| 1e641ef | Rebuild tar paths in place and reuse literal line endings | **897,568** |

The first four rows refer to the regular compact target. The remaining rows refer to the standalone target. Use the latter only for trusted inputs. It omits exception handling, stack protection and unwind tables. A codec failure ends the process immediately. The regular compact executable retains normal error handling.

Compiling everything with the strongest size setting nearly doubled elapsed time on an early sample. The standalone target optimizes frequent arithmetic and prediction loops for speed, leaving setup and format handling optimized for size. Sharing every possible sequence of machine instructions produced a 915,488-byte trial at one stage but inserted extra calls into the mixer. Seven paired samples then took 3.55% longer. The linker's 16 KiB page alignment means a code change may save no file bytes until another change lets the program fit into one fewer page.

MR gives a separate example of how changing a loop affects both size and speed. The compiler emitted many copies of fixed-length operations. Each training worker also read and wrote the same gradient accumulators eight times per tile. The revised loop feeds an entire tile to the gradient calculation and preserves the original pixel order for each weight. It reuses rows without a horizontal shift and shares the same tile across output blocks. Temporary storage for gathered states grows from 12 to 96 KiB per active gradient job. At 3c1524b, seven alternating pairs of 64 lessons took 15.3% less elapsed training time in aggregate. Forecasting 2,048 pixels after each training run took 0.08% more time. The probabilities matched byte for byte. Short MR inputs can skip training, so ordinary prefix tests would have missed this change.

The later link protects the mixer, prefetch and X-ray arithmetic loops from the extra calls. Compared with 3c1524b, twelve alternating encode and decode pairs took 0.62% more elapsed time and 0.38% more cycles. Results varied by file. Three short Webster pairs took 2.46% longer. Extending the exemptions to more recurrent functions kept the same file length and failed to improve Webster.

The final Samba change removes two dynamic imports. The code builds the member path directly in its tar field and uses a view of a literal for each line ending. A separate component test reassembled the entire 21,606,400-byte tar identically, including 1,573 headers and 39 character tables. Over three alternating passes, median time fell from 17.98 to 13.39 ms for 72 header reconstructions and from 196.95 to 179.65 ms for six passes through the tables. These short timings cover the transforms alone.

### Final checks at 1e641ef

Both default and SME builds passed all 89 fast cases and the edge suite. The two compact and two standalone executables each encoded 12 short fixtures to the exact previous archive bytes and independently decoded those earlier archives. All four signatures passed strict verification.

| Build | Release with symbols | Regular compact | Standalone |
| --- | ---: | ---: | ---: |
| Default | 2,040,520 | 1,756,928 | 897,568 |
| SME enabled | 2,057,800 | 1,773,408 | 897,568 |

With Apple Clang 17 and the macOS 15.5 SDK, 11 sample encode and decode pairs took 28.638 seconds with the final standalone SME build and 28.768 with the 2,452,992-byte compact SME baseline. Both timings include startup and file I/O. Each pair uses independent reference bytes for decoding. Run order alternates by case and reverses for decode. The samples include 65,000 SAO stars, 76 full-width X-ray rows, about 800 KB of NCI records and eight smaller inputs. OSDB was checked for correctness only. Elapsed time was close overall. The standalone build used 1.36% more cycles. The Samba and Mozilla samples took 4.54% and 2.28% less elapsed time, while Webster and XML took 3.84% and 2.77% more. These are short measurements on one machine.

The full SAO and NCI inputs also passed exact archive and independent decode comparisons with the measured references. Each time below covers one run in seconds. The two directions combined took 0.94% less time for SAO and 3.65% more for NCI. The shorter NCI sample had favored the standalone build by 1.37%. The full-file timing is more representative. We have not timed all twelve full files again at this revision.

| Full file | Archive bytes | Baseline encode | Baseline decode | Standalone encode | Standalone decode |
| --- | ---: | ---: | ---: | ---: | ---: |
| sao | 1,804,484 | 7.091 | 7.354 | 7.013 | 7.295 |
| nci | 142,924 | 18.161 | 18.162 | 18.813 | 18.838 |

The same SME executable decoded the full 3,394,300-byte X-ray reference in 73.610 seconds. All 8,474,240 restored bytes matched the original.
