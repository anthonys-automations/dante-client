/*
 * getpeername(2)/getsockname(2) on sockets whose non-blocking connect is in
 * progress through libdsocks (as libcurl does right after connect()), then
 * wait for the connects to finish.  Those calls must not tear down the
 * connect: the wrappers drop the entry of a socket that is "not ours", and
 * for a connect in progress dropping the entry closes the socket negotiating
 * with the proxy, while the program's placeholder's address does not match
 * the proxy connection's yet.
 *
 * usage: pendingpeercheck N    (proxy delaying CONNECT replies ~1 s)
 * Exits non-zero unless all N connects deliver the proxy's "hello".
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
   int n = argc > 1 ? atoi(argv[1]) : 20, i, ok = 0;
   int *fd = calloc(n, sizeof(int)), *done = calloc(n, sizeof(int));
   struct timespec start, now;

   for (i = 0; i < n; ++i) {
      struct sockaddr_in sin;
      struct sockaddr_storage ss;
      socklen_t len;

      fd[i] = socket(AF_INET, SOCK_STREAM, 0);
      fcntl(fd[i], F_SETFL, fcntl(fd[i], F_GETFL) | O_NONBLOCK);
      memset(&sin, 0, sizeof(sin));
      sin.sin_family      = AF_INET;
      sin.sin_port        = htons(6881 + i);
      sin.sin_addr.s_addr = htonl(0xc0000201 + i % 200);
      if (connect(fd[i], (struct sockaddr *)&sin, sizeof(sin)) != 0
      &&  errno != EINPROGRESS) {
         perror("connect");
         return 1;
      }
      len = sizeof(ss);
      (void)getpeername(fd[i], (struct sockaddr *)&ss, &len);  /* ENOTCONN */
      len = sizeof(ss);
      (void)getsockname(fd[i], (struct sockaddr *)&ss, &len);
   }

   clock_gettime(CLOCK_MONOTONIC, &start);
   do {
      struct pollfd *pfd = calloc(n, sizeof(*pfd));

      for (i = 0; i < n; ++i) {
         pfd[i].fd     = done[i] ? -1 : fd[i];
         pfd[i].events = POLLIN;
      }
      if (poll(pfd, n, 200) > 0)
         for (i = 0; i < n; ++i) {
            char buf[16];
            ssize_t r;

            if (done[i] || !(pfd[i].revents & (POLLIN | POLLHUP | POLLERR)))
               continue;
            if ((r = read(fd[i], buf, sizeof(buf))) == -1 && errno == EAGAIN)
               continue;
            done[i] = 1;
            if (r > 0 && memmem(buf, (size_t)r, "hello", 5) != NULL)
               ++ok;
         }
      free(pfd);
      clock_gettime(CLOCK_MONOTONIC, &now);
   } while (ok < n && now.tv_sec - start.tv_sec < 8);

   printf("%s: %d of %d connects completed after getpeername()/getsockname() "
          "while in progress\n", ok == n ? "ok" : "FAIL", ok, n);
   return ok != n;
}
