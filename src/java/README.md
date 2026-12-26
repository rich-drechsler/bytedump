## Bytedump - Java Version

This Java version of bytedump was written by hand (without any AI assistance)
and added to this repository in July 2025 alongside the original Bash script.
It was the first translation of the Bash implementation and is where I worked
out the vague constraint that the source code "resemble" the Bash script
closely enough that understanding one implementation would help you follow the
other, while producing identical dumps for documented command line options.

Unlike the Bash script, this version reads raw bytes directly and generates
every dump itself without relying on `xxd` or any other external program, so
it's fast and quite competitive on large files. Because it replaced Bash's
string-based associative arrays with typed variables and direct I/O while
preserving the overall workflow, it also ended up serving as the primary
structural model for the Python, Perl, and C versions that Gemini generated
later.

None of the Java files use a package statement, which keeps everything in a
single flat directory. A few files in this directory that might be worth a
look are

    ByteDump.java
    RegexManager.java
    Terminator.java
    launcher_template.sh

`RegexManager.java` and `Terminator.java` were written to smooth out
structural differences between Java and Bash regular expression matching and
error handling, and both could be useful in unrelated Java applications. The
Bash script `launcher_template.sh` is used to build the `bytedump-java`
wrapper and is probably a much better example of what Bash really should be
used for than `bytedump-bash.sh`.

