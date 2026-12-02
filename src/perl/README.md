## Bytedump Perl Version

This is a Perl version of Bytedump that was generated entirely by Gemini 4 Neon
using the existing Bash, Java, and Python implementations as its reference. Even
though the work could easily have been completed in a day, the lack of attention
by the human involved in the project stretched the timeline out to almost a month.
As usual, it was written under the vague constraint that the source code "resemble"
existing implementations and the requirement that identical command lines should
produce identical dumps (assuming only documented options are used).

The initial version of the Perl implementation that you'll find in this repository
is very close to the one that Gemini produced. I only recall noticing one mistake
in the program's output, some hallucinated help text, an obscure option parsing
failure, and some cosmetic source code issues. All of them were easy to find and
fix, so at this point every dump that I've tried with this Perl script has
generated the output that I expected.

My original intention was to share the Gemini chat that I used to build the Perl
version, but it ended up being really long and filled with my sloppy typing and
careless mistakes. At the end, when I skimmed through the entire chat, I found it
to be a confusing mess and decided that sharing the chat was pointless.
