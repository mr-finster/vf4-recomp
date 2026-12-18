#!/bin/sh
# best.sh BIN MODE WORKLOAD MILLIONS: the best of 3 runs' ns per instruction (and the state, the code's size)
best=999999; line=
for i in 1 2 3; do
  out=$("$1" "$2" "$3" "$4" 2>/dev/null)
  ns=$(echo "$out" | sed 's/.* s, *\([0-9.]*\) ns each.*/\1/')
  if [ "$(echo "$ns < $best" | bc)" = 1 ]; then best=$ns; line=$out; fi
done
echo "$line" | sed 's/  *M instructions, *[0-9.]* s,//; s/each, *[0-9.]* MIPS/each/; s/; entries.*/]/'
