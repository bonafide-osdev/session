# session

A user's session has all of their windows on BFOS, and a copy of what's in each. It's a program of the user's: the first of
their programs that wants a window starts it (`libge` does that), and it ends when nothing needs it any more.

Anything that shows the windows is a viewer. The graphics engine is one, and there can be others, on other machines too. They
all talk xw-multiplexer's protocol (`graphics/xwm.h`, in `lib`), as a viewer of its own does with `xw-server`. What programs
say is in `graphics/session.h`.

- `main.c`: what comes from where, and when to end
- `program.c`: programs, and what they say
- `window.c`: the windows, and what's in them
- `viewer.c`: viewers, and what each still has to be told
- `input.c`: keys and the mouse, from whichever viewer was used last
- `test`: all of that but `main.c`, on Linux, with programs and viewers that check each other

It's under the GPLv3.
