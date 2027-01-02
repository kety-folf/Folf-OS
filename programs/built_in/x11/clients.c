#include "x.h"

#include "connect.h"
#include "pixels.h"

// The programs that are connected, what they send, and everything they have made

#define NAME "/tmp/.X11-unix/X0"
#define READ_SIZE 65536
#define MOST_TO_READ (256 * 1024) // from one program, before the others get their turn
#define MOST_UNREAD (64 * 1024 * 1024) // what a program doesn't read. Then it has to go.
#define HURRY_TIME 10 // ms, while a program still has to read something

struct Client clients[MOST_CLIENTS];
static int server;
static bool has_failed; // this request did already

// ---- Things with a number ----

#define NUM_LISTS 4096
static struct Thing* things[NUM_LISTS];

static struct Thing** list_of(uint32_t id) {
    return &things[(id ^ id >> 12 ^ id >> 21) % NUM_LISTS];
}

void things_add(struct Thing* thing, uint32_t id, enum Kind kind, struct Client* client) {
    *thing = (struct Thing) { .id = id, .kind = kind, .client = client, .next = *list_of(id) };
    *list_of(id) = thing;
}

void things_remove(struct Thing* thing) {
    for (struct Thing** place = list_of(thing->id); *place != NULL; place = &(*place)->next) {
        if (*place == thing) {
            *place = thing->next;
            return;
        }
    }
}

static struct Thing* find_any(uint32_t id) {
    struct Thing* thing = *list_of(id);

    while (thing != NULL && thing->id != id) {
        thing = thing->next;
    }
    return thing;
}

struct Thing* things_find(uint32_t id, enum Kind kind) {
    struct Thing* thing = find_any(id);

    return thing != NULL && thing->kind == kind ? thing : NULL;
}

bool clients_can_add(const struct Request* request, uint32_t id) {
    if (id >> CLIENT_BITS != request->client->base >> CLIENT_BITS || find_any(id) != NULL) {
        fail(request, BAD_ID, id);
        return false;
    }
    return true;
}

static void destroy(struct Thing* thing) {
    switch (thing->kind) {
        case IS_WINDOW:
            window_destroy((struct Window*) thing);
            return;
        case IS_PIXMAP:
            things_remove(thing);
            pixmap_release((struct Pixmap*) thing);
            return;
        case IS_GC:
            gc_destroy((struct GC*) thing);
            return;
        case IS_FONT:
            things_remove(thing);
            font_release((struct Font*) thing);
            return;
        case IS_CURSOR:
            things_remove(thing);
            cursor_release((struct Cursor*) thing);
            return;
        case IS_COLORMAP:
            things_remove(thing);
            x_free(thing);
            return;
        case IS_PICTURE:
            picture_destroy(thing);
            return;
        case IS_GLYPHS:
            things_remove(thing);
            glyphs_release(thing);
            return;
    }
}

static void destroy_all(const struct Client* client) {
    for (int i = 0; i < NUM_LISTS; i++) {
        struct Thing* thing = things[i];

        while (thing != NULL) {
            if (thing->client == client) {
                destroy(thing);
                thing = things[i]; // others may be gone now too
            } else {
                thing = thing->next;
            }
        }
    }
}

// ---- Answers ----

static uint8_t* make_room(struct Client* client, uint32_t size) {
    if (client->out_size + size > client->out_room) {
        uint32_t room = client->out_room * 2 > client->out_size + size ? client->out_room * 2 : client->out_size + size + READ_SIZE;
        uint8_t* out = x_resize(client->out, room);

        if (out == NULL || client->out_size > MOST_UNREAD) {
            // it can't go on without this
            static uint8_t* nowhere;
            nowhere = x_resize(nowhere, size);
            if (nowhere == NULL) {
                exit(1);
            }
            client->out = out != NULL ? out : client->out;
            client->out_room = out != NULL ? room : client->out_room;
            client->is_ending = true;
            return memset(nowhere, 0, size);
        }
        client->out = out;
        client->out_room = room;
    }
    uint8_t* place = client->out + client->out_size;
    client->out_size += size;
    return memset(place, 0, size);
}

void fail(const struct Request* request, enum Problem problem, uint32_t value) {
    if (has_failed) {
        return;
    }
    has_failed = true;
    uint8_t* error = make_room(request->client, 32);

    error[1] = problem;
    set16(error + 2, request->client->sequence);
    set32(error + 4, value);
    set16(error + 8, request->code == RENDER_CODE ? request->detail : 0);
    error[10] = request->code;
}

uint8_t* answer(const struct Request* request, uint8_t detail, uint32_t extra) {
    extra = (extra + 3) / 4 * 4;
    uint8_t* data = make_room(request->client, 32 + extra);

    data[0] = 1;
    data[1] = detail;
    set16(data + 2, request->client->sequence);
    set32(data + 4, extra / 4);
    return data;
}

void send_event(struct Client* client, const uint8_t event[32]) {
    uint8_t* data = make_room(client, 32);

    memcpy(data, event, 32);
    if ((event[0] & 0x7F) != KEYMAP) {
        set16(data + 2, client->sequence);
    }
}

// ---- Connections ----

bool clients_start() {
    server = server_open_program(NAME);
    return server >= 0;
}

int clients_count() {
    int count = 0;

    for (int i = 0; i < MOST_CLIENTS; i++) {
        count += clients[i].is_used;
    }
    return count;
}

static void accept() {
    struct Client* client = clients;

    while (client < clients + MOST_CLIENTS && client->is_used) {
        client++;
    }
    int file = server_accept(server);
    if (file < 0) {
        return;
    }
    if (client == clients + MOST_CLIENTS) {
        file_close(file);
        return;
    }
    *client = (struct Client) { .is_used = true, .file = file, .base = (uint32_t) (client - clients + 1) << CLIENT_BITS };
}

void clients_wait() {
    int files[MOST_CLIENTS + 2] = { MY_WINDOWS, server };
    int count = 2;
    int64_t time = clients_count() > 0 ? 1000 : 10000;

    for (int i = 0; i < MOST_CLIENTS; i++) {
        if (clients[i].is_used) {
            files[count++] = clients[i].file;
            time = clients[i].out_size > 0 ? HURRY_TIME : time;
        }
    }
    int first = wait_for_any(files, count, time);
    if (first == count && clients_count() == 0) {
        exit(0); // nobody needs it. The next program starts it again.
    }
    if (file_can_read(server)) {
        accept();
    }
}

static void take_requests(struct Client* client) {
    uint32_t done = 0;

    while (!client->is_ending) {
        uint8_t* data = client->in + done;
        uint32_t left = client->in_size - done;
        uint64_t size;

        if (!client->is_set_up) {
            // it says hello, and with which secret. Only programs of the same person get here.
            if (left < 12) {
                break;
            }
            size = 12 + (get16(data + 6) + 3) / 4 * 4 + (get16(data + 8) + 3) / 4 * 4;
            if (data[0] != 'l') {
                client->is_ending = true;
                break;
            }
        } else {
            if (left < 4) {
                break;
            }
            size = (uint64_t) get16(data + 2) * 4;
            if (size == 0) {
                // a big one, from the extension BIG-REQUESTS
                if (left < 8) {
                    break;
                }
                size = (uint64_t) get32(data + 4) * 4;
                if (size < 8 || size > MOST_UNREAD) {
                    client->is_ending = true;
                    break;
                }
            }
        }
        if (left < size) {
            if (client->in_room < size + READ_SIZE) {
                uint8_t* in = x_resize(client->in, size + READ_SIZE);

                if (in == NULL) {
                    client->is_ending = true;
                    break;
                }
                client->in = in;
                client->in_room = size + READ_SIZE;
            }
            break;
        }
        if (!client->is_set_up) {
            client->is_set_up = true;
            setup_write(client);
        } else {
            client->sequence++;
            has_failed = false;
            requests_run(client, data, size);
        }
        done += size;
    }
    memmove(client->in, client->in + done, client->in_size - done);
    client->in_size -= done;
}

void clients_read() {
    for (int i = 0; i < MOST_CLIENTS; i++) {
        struct Client* client = &clients[i];
        uint32_t total = 0;

        while (client->is_used && !client->is_ending && total < MOST_TO_READ && file_can_read(client->file)) {
            if (client->in_room < client->in_size + READ_SIZE) {
                client->in = x_resize(client->in, client->in_size + READ_SIZE);
                client->in_room = client->in_size + READ_SIZE;
                if (client->in == NULL) {
                    exit(1);
                }
            }
            int64_t size = file_read(client->file, client->in + client->in_size, client->in_room - client->in_size);
            if (size <= 0) {
                client->is_ending = true;
                break;
            }
            client->in_size += size;
            client->last_time = server_time();
            total += size;
            take_requests(client);
        }
    }
}

void clients_write() {
    for (int i = 0; i < MOST_CLIENTS; i++) {
        struct Client* client = &clients[i];

        if (!client->is_used || client->out_size == 0) {
            continue;
        }
        uint32_t done = 0;
        while (done < client->out_size) {
            int64_t size = file_write_now(client->file, client->out + done, client->out_size - done);

            if (size < 0) {
                client->is_ending = true;
                done = client->out_size;
            }
            if (size <= 0) {
                break;
            }
            done += size;
        }
        memmove(client->out, client->out + done, client->out_size - done);
        client->out_size -= done;
    }
}

void clients_remove_ended() {
    for (int i = 0; i < MOST_CLIENTS; i++) {
        struct Client* client = &clients[i];

        if (client->is_used && client->is_ending) {
            file_close(client->file);
            selections_forget(client, NULL);
            input_forget_client(client);
            window_forget_client(client);
            destroy_all(client);
            x_free(client->in);
            x_free(client->out);
            *client = (struct Client) { 0 };
        }
    }
}
