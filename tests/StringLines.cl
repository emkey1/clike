// A string may run over several lines, and what looks like a directive there is text.
int main() {
  str program = "/* two lines
#include <stdio.h>
#ifdef NEVER
#define TWO 2
";
#ifndef NEVER
  printf("%s%d\n", program, strlen(program));
#endif
  return 0;
}
