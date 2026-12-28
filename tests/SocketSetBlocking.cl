// CLike has no boolean: 1 and 0 say whether calls on the socket wait.
int main() {
  int srv = socketcreate(0);
  printf("bind %d\n", socketbindaddr(srv, "127.0.0.1", 0));
  socketlisten(srv, 1);
  socketsetblocking(srv, 0);
  printf("told %d\n", socketlasterror());
  int conn = socketaccept(srv); // Nobody comes, so this would wait for ever.
  printf("accept %d\n", conn);
  socketsetblocking(srv, 1);
  printf("told %d\n", socketlasterror());
  socketclose(srv);
  return 0;
}
