#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Download files from web servers.

#define HTTP_HOST_SIZE 254
#define HTTP_PATH_SIZE 1024

struct HttpUrl {
    bool is_secure; // HTTPS
    char host[HTTP_HOST_SIZE];
    uint16_t port;
    char path[HTTP_PATH_SIZE]; // always starts with "/"
};

struct HttpHandlers {
    // Gets the file, piece by piece. Return what went wrong to stop, or NULL.
    const char* (*take)(const uint8_t* data, uint32_t length);

    // Called often while waiting. Return true to stop.
    bool (*should_stop)();
};

// Both return what is wrong, or NULL if everything is fine. Call net_connect()
// before http_get.
const char* http_read_url(const char* text, struct HttpUrl* url);
const char* http_get(const struct HttpUrl* url, const struct HttpHandlers* handlers);

// About the last http_get that worked: where the file really was, because servers
// can forward us, and what kind of file the server says it is.
void http_last_address(char* text, size_t size);
const char* http_last_type();
