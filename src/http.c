#include "bd_internal.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

static void send_all(int fd, const void *buf, size_t len) {
    const char *p = buf;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n <= 0) return;
        p += n;
        len -= (size_t)n;
    }
}

static void send_str(int fd, const char *s) {
    send_all(fd, s, strlen(s));
}

static void send_404(int fd) {
    send_str(fd, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
}

static void send_file(int fd, const char *path, const char *ctype) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        send_404(fd);
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    char hdr[256];
    snprintf(hdr, sizeof hdr,
             "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %ld\r\nConnection: close\r\n\r\n",
             ctype, sz);
    send_str(fd, hdr);
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) send_all(fd, buf, n);
    fclose(f);
}

static void http_handle(int fd, const char *repo) {
    char req[8192];
    ssize_t r = read(fd, req, sizeof req - 1);
    if (r <= 0) return;
    req[r] = 0;
    char method[16], target[2048];
    if (sscanf(req, "%15s %2047s", method, target) != 2) {
        send_str(fd, "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n");
        return;
    }
    char *q = strchr(target, '?');
    if (q) *q = 0;
    if (strcmp(method, "GET") != 0) {
        send_str(fd, "HTTP/1.1 405 Method Not Allowed\r\nContent-Length: 0\r\n\r\n");
        return;
    }
    if (strncmp(target, "/chunks/", 8) == 0) {
        const char *h = target + 8;
        if (!bd_is_hex64(h)) {
            send_404(fd);
            return;
        }
        char path[BD_MAX_PATH + 2120];
        snprintf(path, sizeof path, "%s/chunks/%c%c/%s", repo, h[0], h[1], h);
        send_file(fd, path, "application/octet-stream");
    } else if (strncmp(target, "/snapshots/", 11) == 0) {
        const char *name = target + 11;
        char path[BD_MAX_PATH + 2120];
        if (!bd_snap_path(repo, name, path, sizeof path)) {
            send_404(fd);
            return;
        }
        send_file(fd, path, "text/plain");
    } else if (strcmp(target, "/") == 0) {
        send_str(fd, "backupd repository server\n");
    } else {
        send_404(fd);
    }
}

int bd_serve(const char *repo, int port) {
    signal(SIGPIPE, SIG_IGN);
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) {
        perror("socket");
        return 1;
    }
    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof opt);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);
    if (bind(srv, (struct sockaddr *)&addr, sizeof addr) != 0) {
        perror("bind");
        close(srv);
        return 1;
    }
    if (listen(srv, 16) != 0) {
        perror("listen");
        close(srv);
        return 1;
    }
    printf("backupd http server listening on port %d\n", port);
    fflush(stdout);
    for (;;) {
        int fd = accept(srv, NULL, NULL);
        if (fd < 0) continue;
        http_handle(fd, repo);
        close(fd);
    }
    return 0;
}
