int ready = 0;
int port = 54322; // or the first free one after it

void server() {
  int srv = socketcreate(0);
  while (socketbind(srv, port) != 0 && port < 54522) port = port + 1;
  socketlisten(srv, 1);
  ready = 1;
  int conn = socketaccept(srv);
  mstream ms = socketreceive(conn, 1024);
  socketsend(conn, ms);
  mstreamfree(&ms);
  socketclose(conn);
  socketclose(srv);
}

int main() {
  int tid = spawn server();
  while (!ready)
    delay(10);
  int s = socketcreate(0);
  socketconnect(s, "127.0.0.1", port);
  socketsend(s, "hi");
  mstream resp = socketreceive(s, 1024);
  printf("%s\n", mstreambuffer(resp));
  mstreamfree(&resp);
  socketclose(s);
  join tid;
  return 0;
}
