## Bytedump Source Directory

This is the source directory where you'll find the Bash, Java, Perl, and Python
versions of an application named bytedump. They might be worth a look if you're
familiar with (or perhaps just curious about) Bash, Java, Perl, Python, or even
GNU make. I hope you'll notice quite a bit of similarity if you decide to look
at the four implementations.

## Makefiles

More...

## Bash Version

More...

## Java Version

I think what's here works and I'm reasonably satisfied with the new Java version,
but you'll undoubtedly have to work harder than I originally hoped to follow the
source code and understand some of the decisions I made in the Java implementation.
Besides requiring that the Bash and Java versions accept the same (non-debugging)
options and produce identical output, I also imposed the vague constraint,

    The Bash and Java versions should "resemble" each other closely enough
    that understanding one of the implementations could help you understand
    the other.

on the source code in the Bash and Java implementations. If you're curious about
what "resemble" means take a look at the

    bash/bytedump-bash.sh

and

    java/ByteDump.java

files - even though they're completely different languages I think you'll be able
to see some similarity.

## Perl Version

More...

## Python Version

More...

## Coming Someday (maybe)...

Eventually expect implementations in languages, like C, Go, or Rust.

