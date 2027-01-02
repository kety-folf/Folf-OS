#include "network_cards.h"

#include <stddef.h>

static struct NetworkCard* cards[MOST_NETWORK_CARDS];
static int count = 0;

bool network_cards_add(struct NetworkCard* card) {
    if (count == MOST_NETWORK_CARDS) {
        return false;
    }
    cards[count++] = card;
    return true;
}

void network_cards_remove(struct NetworkCard* card) {
    int kept = 0;

    for (int i = 0; i < count; i++) {
        if (cards[i] != card) {
            cards[kept++] = cards[i];
        }
    }
    count = kept;
}

void network_cards_clear() {
    count = 0;
}

int network_cards_count() {
    return count;
}

struct NetworkCard* network_cards_choose(struct NetworkCard* old) {
    bool is_old_there = false;

    for (int i = 0; i < count; i++) {
        is_old_there |= cards[i] == old;
    }
    if (is_old_there && old->has_link(old)) {
        return old;
    }
    for (int i = 0; i < count; i++) {
        if (cards[i]->has_link(cards[i])) {
            return cards[i];
        }
    }
    return is_old_there ? old : count > 0 ? cards[0] : NULL;
}
