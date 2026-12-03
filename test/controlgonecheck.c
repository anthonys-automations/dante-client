/*
 * A connect in progress whose control socket (libdsocks's socket negotiating
 * with the proxy) gets closed by someone else must fail, not take the program
 * down or steal another socket.  libdsocks dup2()s that socket onto the
 * program's descriptor when the proxy replies; if the number was closed
 * meanwhile, dup2() failed with EBADF and libdsocks aborted (assertion
 * "errno != EBADF" in sigio()); if the number had been reused, libdsocks
 * moved the unrelated socket onto the program's descriptor and closed the
 * number under its new owner.  Such a close comes from code closing a number
 * twice, e.g. after libdsocks's own entry copies shared one control socket.
 *
 * Worse, the reply was not matched to its connect any more (left hanging),
 * and once the number was reused for the control socket of the next
 * connect, that connect's reply went to the stale entry.
 *
 * usage: controlgonecheck closed|reused|none   (proxy delaying replies ~1 s)
 * Starts a non-blocking connect, closes the descriptors libdsocks opened for
 * it (all but the connect-child pipes, which exist before), optionally
 * reuses the numbers, and waits for the reply; then one more connect.
 * Exits non-zero if the process dies, the connect hangs, a reused socket
 * changes, or the next connect does not work.
 */
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int nbconnect(int i)
{
   struct sockaddr_in sin;
   int s = socket(AF_INET, SOCK_STREAM, 0);

   fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
   memset(&sin, 0, sizeof(sin));
   sin.sin_family      = AF_INET;
   sin.sin_port        = htons(6881 + i);
   sin.sin_addr.s_addr = htonl(0xc0000201 + i);
   if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) != 0 && errno != EINPROGRESS) {
      perror("connect");
      exit(1);
   }
   return s;
}

static int isopen(int fd)
{
   return fcntl(fd, F_GETFD) != -1;
}

/* wait for "hello" on s; 1 hello, 0 error/eof, -1 timeout */
static int waitreply(int s)
{
   struct timespec start, now;

   clock_gettime(CLOCK_MONOTONIC, &start);
   do {
      struct pollfd pfd = { s, POLLIN, 0 };
      char buf[16];
      ssize_t r;

      if (poll(&pfd, 1, 100) == 1) {
         if ((r = read(s, buf, sizeof(buf))) == -1 && errno == EAGAIN)
            continue;
         return r > 0 && memmem(buf, (size_t)r, "hello", 5) != NULL;
      }
      clock_gettime(CLOCK_MONOTONIC, &now);
   } while (now.tv_sec - start.tv_sec < 6);
   return -1;
}

int main(int argc, char **argv)
{
   int reuse = argc > 1 && strcmp(argv[1], "reused") == 0;
   int none  = argc > 1 && strcmp(argv[1], "none") == 0;
   int s, fd, bad = 0, nclosed = 0, reused[64], nreused = 0, i, r;
   struct stat st[64];

   /* first connect: starts the connect-child, so its pipes exist already */
   s = nbconnect(0);
   waitreply(s);
   close(s);

   {
      int before[1024] = { 0 };

      for (fd = 0; fd < 1024; ++fd)
         before[fd] = isopen(fd);

      s = nbconnect(1);

      for (fd = 0; fd < 1024; ++fd)
         if (!none && fd != s && !before[fd] && isopen(fd)) {
            close(fd);
            ++nclosed;
            if (reuse && nreused < 64) {
               int n = socket(AF_INET, SOCK_DGRAM, 0);

               if (n != fd) {
                  close(n);
                  continue;
               }
               fstat(n, &st[nreused]);
               reused[nreused++] = n;
            }
         }
   }

   {
      struct timespec t0, t1;

      clock_gettime(CLOCK_MONOTONIC, &t0);
      r = waitreply(s);
      clock_gettime(CLOCK_MONOTONIC, &t1);
      fprintf(stderr, "TIMING reply after %.2f s: %d\n",
              (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9, r);
   }

   for (i = 0; i < nreused; ++i) {
      struct stat now;

      if (fstat(reused[i], &now) != 0
      ||  now.st_ino != st[i].st_ino || now.st_dev != st[i].st_dev) {
         printf("  reused fd %d was closed or replaced\n", reused[i]);
         ++bad;
      }
   }
   if (r == -1) {
      printf("  connect hung: neither completed nor failed\n");
      ++bad;
   }
   if (nclosed == 0 && !none) {
      printf("  found no control socket to close\n");
      ++bad;
   }

   /* and libdsocks still works */
   s = nbconnect(2);
   if (waitreply(s) != 1) {
      printf("  next connect failed\n");
      ++bad;
   }

   printf("%s: connect whose control socket was closed%s: %s, %d fd(s) closed\n",
          bad ? "FAIL" : "ok", reuse ? " and reused" : "",
          r == 1 ? "hello" : r == 0 ? "failed" : "timed out", nclosed);
   return bad != 0;
}
