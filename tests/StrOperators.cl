// What a str can do that C has no word for: switch on it, + with numbers, == and < by text, and NULL.
int code(str command) {
  switch (command) {
    case "add": return 1;
    case "b":
    case "sub": return 2;
    case "": return 3;
    default: return 9;
  }
}

int main() {
  printf("%d %d %d %d %d\n", code("add"), code("b"), code("sub"), code(""), code("other"));

  double d = 2.5;
  float f = 1.5;
  str s = "d=" + d + " f=" + f + " n=" + 7;
  s += " ";
  s += 0.25;
  printf("%s\n", s);

  str empty = "";
  printf("%d %d %d\n", empty == NULL, s != NULL, getenv("NO_SUCH_NAME_HERE") == NULL);
  printf("%d %d %d\n", s == "a", "b" < "c", empty == "");
  return 0;
}
