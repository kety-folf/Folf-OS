#include "wave.h"
#include "files.h"

// A file is made of parts: four letters, a size, and the data. "fmt " says what the sound is
// like, and "data" is the sound.

#define HEADER_SIZE 12
#define PART_SIZE 8
#define FORMAT_SIZE 40 // at most; the normal one has 16
#define FORMAT_NUMBERS 1
#define FORMAT_FLOATS 3
#define FORMAT_LONG 0xFFFE // then the real one comes later
#define MOST_CHANNELS 8
#define MOST_RATE 384000
#define NO_WAVE "this isn't a WAV file, or it is damaged"

static uint32_t get16(const uint8_t* data) {
    return data[0] | data[1] << 8;
}

static uint32_t get32(const uint8_t* data) {
    return get16(data) | get16(data + 2) << 16;
}

bool wave_is_name(const char* name) {
    size_t length = strlen(name);

    return length >= 4 && name[length - 4] == '.' && (name[length - 3] | 32) == 'w' && (name[length - 2] | 32) == 'a' && (name[length - 1] | 32) == 'v';
}

// Returns how much there was, which is less only at the end.
static size_t read_all(int file, uint8_t* data, size_t size) {
    size_t done = 0;

    while (done < size) {
        int64_t result = file_read(file, data + done, size - done);

        if (result <= 0) {
            break;
        }
        done += result;
    }
    return done;
}

static bool skip(struct Wave* wave, uint64_t size) {
    while (size > 0) {
        size_t length = size < WAVE_BUFFER ? size : WAVE_BUFFER;

        if (read_all(wave->file, wave->buffer, length) < length) {
            return false;
        }
        size -= length;
    }
    return true;
}

static const char* read_format(struct Wave* wave, const uint8_t* format, uint32_t size) {
    uint32_t kind = get16(format);

    if (kind == FORMAT_LONG && size >= FORMAT_SIZE) {
        kind = get16(format + 24);
    }
    wave->channels = get16(format + 2);
    wave->rate = get32(format + 4);
    wave->bytes = get16(format + 14) / 8;
    wave->is_float = kind == FORMAT_FLOATS;
    if (kind != FORMAT_NUMBERS && !wave->is_float) {
        return "the sound in it is packed in a way that Folf-OS doesn't know";
    }
    if (wave->channels == 0 || wave->channels > MOST_CHANNELS || wave->rate == 0 || wave->rate > MOST_RATE || get16(format + 14) % 8 != 0
        || wave->bytes == 0 || wave->bytes > 4 || (wave->is_float && wave->bytes != 4)) {
        return "this kind of WAV file isn't supported";
    }
    return NULL;
}

static const char* find_sound(struct Wave* wave) {
    uint8_t data[FORMAT_SIZE];
    bool has_format = false;

    if (read_all(wave->file, data, HEADER_SIZE) < HEADER_SIZE || memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "WAVE", 4) != 0) {
        return NO_WAVE;
    }
    while (read_all(wave->file, data, PART_SIZE) == PART_SIZE) {
        uint32_t size = get32(data + 4);
        uint64_t rest = (uint64_t) size + size % 2; // they start at an even place

        if (memcmp(data, "data", 4) == 0 && has_format) {
            uint32_t frame = wave->channels * wave->bytes;

            wave->left = size - size % frame;
            wave->frames = wave->left / frame * SOUND_RATE / wave->rate;
            return NULL;
        }
        if (memcmp(data, "fmt ", 4) == 0 && size >= 16) {
            uint32_t length = size < FORMAT_SIZE ? size : FORMAT_SIZE;

            if (read_all(wave->file, data, length) < length) {
                return NO_WAVE;
            }
            const char* problem = read_format(wave, data, length);
            if (problem != NULL) {
                return problem;
            }
            has_format = true;
            rest -= length;
        }
        if (!skip(wave, rest)) {
            return NO_WAVE;
        }
    }
    return NO_WAVE;
}

const char* wave_open(struct Wave* wave, const char* path) {
    memset(wave, 0, sizeof(*wave));
    wave->file = file_open(path);
    if (wave->file < 0) {
        return problem_name(wave->file);
    }

    const char* problem = find_sound(wave);
    if (problem != NULL) {
        wave_close(wave);
    }
    return problem;
}

void wave_close(struct Wave* wave) {
    file_close(wave->file);
}

// ---- Reading ----

static int32_t read_number_at(const struct Wave* wave, const uint8_t* data) {
    switch (wave->bytes) {
        case 1: return (data[0] - 128) * 256; // these have no sign
        case 2: return (int16_t) get16(data);
        case 3: return (int16_t) get16(data + 1); // the low part is too small to hear
    }
    if (!wave->is_float) {
        return (int16_t) get16(data + 2);
    }

    uint32_t bits = get32(data);
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value >= 1 ? INT16_MAX : value <= -1 ? INT16_MIN : value == value ? (int32_t) (value * 32767) : 0;
}

// The next frame as it is in the file. False at the end.
static bool read_frame(struct Wave* wave, struct SoundFrame* frame) {
    uint32_t size = wave->channels * wave->bytes;

    if (wave->filled - wave->used < size) {
        size_t length = WAVE_BUFFER - WAVE_BUFFER % size;

        length = wave->left < length ? wave->left : length;
        wave->filled = length > 0 ? read_all(wave->file, wave->buffer, length) : 0;
        wave->left = wave->filled < length ? 0 : wave->left - length;
        wave->used = 0;
        if (wave->filled < size) {
            wave->left = 0;
            return false;
        }
    }

    const uint8_t* data = wave->buffer + wave->used;
    frame->left = read_number_at(wave, data);
    frame->right = wave->channels > 1 ? read_number_at(wave, data + wave->bytes) : frame->left;
    wave->used += size;
    return true;
}

static int16_t between(int16_t a, int16_t b, uint64_t place) {
    return a + (int64_t) (b - a) * (int64_t) place / SOUND_RATE;
}

size_t wave_read(struct Wave* wave, struct SoundFrame* frames, size_t count) {
    size_t done = 0;

    if (!wave->is_started) {
        wave->is_started = true;
        wave->is_last = !read_frame(wave, &wave->before);
        if (wave->is_last) {
            wave->place = SOUND_RATE; // nothing at all
        } else if (!read_frame(wave, &wave->after)) {
            wave->after = wave->before;
            wave->is_last = true;
        }
    }
    while (done < count) {
        while (wave->place >= SOUND_RATE && !wave->is_last) {
            wave->place -= SOUND_RATE;
            wave->before = wave->after;
            wave->is_last = !read_frame(wave, &wave->after);
        }
        if (wave->place >= SOUND_RATE) {
            break;
        }
        frames[done].left = between(wave->before.left, wave->after.left, wave->place);
        frames[done].right = between(wave->before.right, wave->after.right, wave->place);
        wave->place += wave->rate;
        done++;
    }
    return done;
}
