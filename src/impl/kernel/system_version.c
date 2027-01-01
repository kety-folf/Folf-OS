#include "system_version.h"
#include "signed_text.h"

#include <stddef.h>

static const char* read_signed_part(struct Text text, struct SystemVersion* system) {
    uint64_t size;

    if (!text_skip(&text, "system ") || !text_read_number(&text, &system->number)
        || !text_skip(&text, "\nversion ") || !text_read_word(&text, text_is_version, system->version, sizeof(system->version))
        || !text_skip(&text, "\nkernel ") || !text_read_number(&text, &size)
        || !text_skip(&text, " ") || !text_read_hex(&text, system->hash, SHA256_SIZE)
        || !text_skip(&text, "\nabout ") || !text_read_word(&text, text_is_description, system->about, sizeof(system->about))
        || !text_skip(&text, "\n") || text.position != text.end || size == 0 || size > MAX_KERNEL_SIZE) {
        return TEXT_BAD;
    }

    system->size = size;
    return NULL;
}

const char* system_version_read(const char* data, uint32_t size, const uint8_t public_key[32], struct SystemVersion* system) {
    struct Text text;
    const char* problem = text_open_signed(data, size, "folf-system 1", public_key, &text);

    return problem != NULL ? problem : read_signed_part(text, system);
}
