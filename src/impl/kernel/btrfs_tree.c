#include "btrfs_parts.h"
#include "memory.h"
#include "string.h"

#include <stddef.h>

// Changes the trees of Btrfs. In a leaf, the items are in order at the start, and their data is
// at the end, from the last item to the first, without gaps.
//
// A node that is on the drive is never changed. It gets copied to another place first, and then
// the node above it has to change too, up to the top.

#define ADDRESS_PLACE 48
#define FLAGS_PLACE 56
#define CHANGED_PLACE 80
#define TREE_PLACE 88
#define COUNT_PLACE 96
#define LEVEL_PLACE 100
#define NEW_KIND ((uint64_t) 1 << 56) // how uses are counted, since 2009

// The way from the top to a leaf
struct Path {
    struct Node* nodes[MOST_LEVELS];
    uint32_t slots[MOST_LEVELS];
};

// ---- Parts of a node ----

static uint32_t count_of(const struct Node* node) {
    return get32(node->data + COUNT_PLACE);
}

static uint8_t* item_at(const struct Node* node, uint32_t slot) {
    return node->data + NODE_HEADER + slot * ITEM_SIZE;
}

static uint8_t* link_at(const struct Node* node, uint32_t slot) {
    return node->data + NODE_HEADER + slot * LINK_SIZE;
}

static uint32_t size_at(const struct Node* node, uint32_t slot) {
    return get32(item_at(node, slot) + KEY_SIZE + 4);
}

static uint8_t* data_at(const struct Node* node, uint32_t slot) {
    return node->data + NODE_HEADER + get32(item_at(node, slot) + KEY_SIZE);
}

static uint32_t leaf_size(const struct Btrfs* drive) {
    return drive->node_size - NODE_HEADER;
}

// Where the data before this item ends
static uint32_t end_of(const struct Btrfs* drive, const struct Node* node, uint32_t slot) {
    return slot == 0 ? leaf_size(drive) : get32(item_at(node, slot - 1) + KEY_SIZE);
}

static uint32_t free_in(const struct Btrfs* drive, const struct Node* node) {
    return end_of(drive, node, count_of(node)) - count_of(node) * ITEM_SIZE;
}

static uint32_t most_links(const struct Btrfs* drive) {
    return leaf_size(drive) / LINK_SIZE;
}

// All changes rely on this. Nodes have a checksum, so only a mistake of someone can break it.
static bool is_good(const struct Btrfs* drive, const struct Node* node) {
    uint32_t end = leaf_size(drive);
    uint32_t count = count_of(node);
    bool is_leaf = node->data[LEVEL_PLACE] == 0;

    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* place = is_leaf ? item_at(node, i) : link_at(node, i);

        if (i > 0 && btrfs_compare(btrfs_read_key(place - (is_leaf ? ITEM_SIZE : LINK_SIZE)), btrfs_read_key(place)) >= 0) {
            return false;
        }
        if (is_leaf) {
            if (size_at(node, i) > end || get32(place + KEY_SIZE) != end - size_at(node, i)) {
                return false;
            }
            end -= size_at(node, i);
        }
    }
    return !is_leaf || end >= count * ITEM_SIZE;
}

// Move the data of this item and all after it, towards the start if by is positive.
static void move_data(const struct Btrfs* drive, struct Node* node, uint32_t slot, int32_t by) {
    uint32_t count = count_of(node);
    uint32_t start = end_of(drive, node, count);
    uint32_t end = end_of(drive, node, slot);
    uint8_t* base = node->data + NODE_HEADER;

    memmove(base + start - by, base + start, end - start);
    for (uint32_t i = slot; i < count; i++) {
        uint8_t* place = item_at(node, i) + KEY_SIZE;
        set32(place, get32(place) - by);
    }
}

// There must be enough room.
static void add_to_leaf(const struct Btrfs* drive, struct Node* node, uint32_t slot, struct Key key, const void* data, uint32_t size) {
    uint32_t count = count_of(node);
    uint32_t end = end_of(drive, node, slot);

    move_data(drive, node, slot, size);
    memmove(item_at(node, slot + 1), item_at(node, slot), (count - slot) * ITEM_SIZE);
    btrfs_write_key(item_at(node, slot), key);
    set32(item_at(node, slot) + KEY_SIZE, end - size);
    set32(item_at(node, slot) + KEY_SIZE + 4, size);
    memcpy(data_at(node, slot), data, size);
    set32(node->data + COUNT_PLACE, count + 1);
}

static void take_from_leaf(const struct Btrfs* drive, struct Node* node, uint32_t slot) {
    uint32_t count = count_of(node);

    move_data(drive, node, slot + 1, -(int32_t) size_at(node, slot));
    memmove(item_at(node, slot), item_at(node, slot + 1), (count - slot - 1) * ITEM_SIZE);
    set32(node->data + COUNT_PLACE, count - 1);
}

static void add_link(struct Node* node, uint32_t slot, struct Key key, const struct Node* to) {
    uint32_t count = count_of(node);
    uint8_t* place = link_at(node, slot);

    memmove(place + LINK_SIZE, place, (count - slot) * LINK_SIZE);
    btrfs_write_key(place, key);
    set64(place + KEY_SIZE, to->address);
    set64(place + KEY_SIZE + 8, to->changed);
    set32(node->data + COUNT_PLACE, count + 1);
}

static void take_link(struct Node* node, uint32_t slot) {
    uint32_t count = count_of(node);

    memmove(link_at(node, slot), link_at(node, slot + 1), (count - slot - 1) * LINK_SIZE);
    set32(node->data + COUNT_PLACE, count - 1);
}

// ---- New nodes ----

// A subvolume can share its nodes with others, which are copies of it from some time.
static bool can_share(const struct Root* root) {
    return root->tree == TREE_MAIN || (root->tree >= FIRST_TREE && root->tree <= LAST_FILE);
}

static void count_size(struct Root* root, int64_t by) {
    if (root->item_size >= OLD_ROOT_SIZE) {
        set64(root->item + 192, get64(root->item + 192) + by);
    }
    root->is_changed = true;
}

// Get an empty node, or a copy of one.
static enum FatResult make_node(struct FatVolume* volume, struct Root* root, uint32_t level, const struct Node* from, struct Node** made) {
    struct Btrfs* drive = volume->other_data;
    uint64_t address;
    enum FatResult result = btrfs_take_node(volume, root->tree == TREE_CHUNKS ? SPACE_CHUNKS : SPACE_NODES, &address);

    if (result != FAT_OK) {
        return result;
    }
    struct Node* node = btrfs_new_node(drive, address, drive->change, true);
    if (node == NULL) {
        return FAT_DEVICE_ERROR;
    }
    if (from != NULL) {
        memcpy(node->data, from->data, drive->node_size);
    } else {
        // the numbers of the drive are in the header, and in every node
        bool has_other_number = (drive->uses & 0x400) != 0;

        memcpy(node->data + 32, drive->header + (has_other_number ? 571 : 32), 16);
        memcpy(node->data + 64, drive->chunk_number, 16);
        node->data[LEVEL_PLACE] = level;
    }
    set64(node->data + ADDRESS_PLACE, address);
    set64(node->data + FLAGS_PLACE, NEW_KIND);
    set64(node->data + CHANGED_PLACE, drive->change);
    set64(node->data + TREE_PLACE, root->tree);
    count_size(root, drive->node_size);
    *made = node;
    return btrfs_use(drive, (struct Use) {
        .address = address, .size = drive->node_size, .is_more = true, .is_node = true, .level = level, .tree = root->tree,
    });
}

// The tree doesn't use this node any more.
static enum FatResult drop_node(struct FatVolume* volume, struct Root* root, struct Node* node) {
    struct Btrfs* drive = volume->other_data;
    struct Use use = { .address = node->address, .size = drive->node_size, .is_node = true, .level = node->data[LEVEL_PLACE], .tree = root->tree };

    count_size(root, -(int64_t) drive->node_size);
    if (node->is_new) {
        btrfs_forget_node(drive, node);
    }
    return btrfs_use(drive, use);
}

// Count everything that a node uses once more or less: for its tree, or for the node itself.
static enum FatResult use_all(struct Btrfs* drive, const struct Node* node, bool is_more, bool is_by_node) {
    uint32_t level = node->data[LEVEL_PLACE];
    enum FatResult result = FAT_OK;

    for (uint32_t i = 0; i < count_of(node) && result == FAT_OK; i++) {
        struct Use use = { .is_more = is_more, .parent = is_by_node ? node->address : 0, .tree = get64(node->data + TREE_PLACE) };

        if (level > 0) {
            use.address = get64(link_at(node, i) + KEY_SIZE);
            use.size = drive->node_size;
            use.is_node = true;
            use.level = level - 1;
        } else {
            struct Key key = btrfs_read_key(item_at(node, i));
            const uint8_t* data = data_at(node, i);

            if (key.kind != KIND_DATA || size_at(node, i) < DATA_SIZE || data[20] == DATA_INSIDE || get64(data + 21) == 0) {
                continue;
            }
            use.address = get64(data + 21);
            use.size = get64(data + 29);
            use.file = key.object;
            use.offset = key.offset - get64(data + 37);
        }
        result = btrfs_use(drive, use);
    }
    return result;
}

// After a node was copied, the copy and maybe the old one use what is below.
static enum FatResult share_below(struct FatVolume* volume, const struct Root* root, struct Node* old, struct Node* copy) {
    struct Btrfs* drive = volume->other_data;
    uint32_t level = old->data[LEVEL_PLACE];
    uint64_t count;
    bool is_by_node;
    enum FatResult result = btrfs_count_uses(volume);

    if (result == FAT_OK) {
        result = btrfs_find_uses(volume, old->address, level, &count, &is_by_node);
    }
    if (result != FAT_OK) {
        return result;
    }
    if (count > 1 && get64(old->data + TREE_PLACE) == root->tree && !is_by_node) {
        // what was counted for this tree belongs to the copy now
        result = use_all(drive, old, true, true);
        return result == FAT_OK ? btrfs_set_by_node(volume, old->address, level) : result;
    }
    if (count > 1 || is_by_node) {
        result = use_all(drive, copy, true, false);
    }
    if (count == 1 && is_by_node && result == FAT_OK) {
        result = use_all(drive, old, false, true);
    }
    return result;
}

// Load a node that may be changed: the one that a link above points to, or the top one.
static enum FatResult load_own(struct FatVolume* volume, struct Root* root, struct Node* above, uint32_t slot, struct Node** own) {
    struct Btrfs* drive = volume->other_data;
    uint8_t* link = above != NULL ? link_at(above, slot) + KEY_SIZE : NULL;
    uint64_t address = link != NULL ? get64(link) : root->address;
    uint64_t changed = link != NULL ? get64(link + 8) : root->changed;
    uint32_t level = above != NULL ? above->data[LEVEL_PLACE] - 1u : root->level;
    struct Node* old;
    struct Node* copy;
    enum FatResult result = btrfs_load_node(volume, address, changed, level, &old);

    if (result != FAT_OK || old->is_new) {
        *own = old;
        return result;
    }
    if (!is_good(drive, old)) {
        return FAT_DAMAGED;
    }
    old->users++;
    result = make_node(volume, root, level, old, &copy);
    if (result == FAT_OK && can_share(root)) {
        result = share_below(volume, root, old, copy);
    }
    old->users--;
    if (result == FAT_OK) {
        result = drop_node(volume, root, old);
    }
    if (result != FAT_OK) {
        return result;
    }
    if (link != NULL) {
        set64(link, copy->address);
        set64(link + 8, copy->changed);
    } else {
        root->address = copy->address;
        root->changed = copy->changed;
    }
    *own = copy;
    return FAT_OK;
}

// ---- Making room ----

// Put another node on top of a tree.
static enum FatResult raise(struct FatVolume* volume, struct Root* root, struct Node* old_top) {
    struct Node* top;

    if (root->level + 1 >= MOST_LEVELS) {
        return FAT_FULL;
    }
    enum FatResult result = make_node(volume, root, root->level + 1, NULL, &top);
    if (result != FAT_OK) {
        return result;
    }
    add_link(top, 0, count_of(old_top) > 0 ? btrfs_read_key(old_top->data + NODE_HEADER) : (struct Key) { 0 }, old_top);
    root->address = top->address;
    root->changed = top->changed;
    root->level++;
    return FAT_OK;
}

// Move everything from a slot on into a new node after this one. The key is for an empty one.
static enum FatResult split(struct FatVolume* volume, struct Root* root, struct Path* path, uint32_t level, uint32_t at, struct Key key) {
    struct Btrfs* drive = volume->other_data;
    struct Node* node = path->nodes[level];
    struct Node* right;
    uint32_t count = count_of(node);

    if (level == root->level) {
        enum FatResult result = raise(volume, root, node);
        if (result != FAT_OK) {
            return result;
        }
        result = load_own(volume, root, NULL, 0, &path->nodes[level + 1]);
        if (result != FAT_OK) {
            return result;
        }
        path->slots[level + 1] = 0;
    }
    enum FatResult result = make_node(volume, root, level, NULL, &right);
    if (result != FAT_OK) {
        return result;
    }
    if (level > 0) {
        memcpy(link_at(right, 0), link_at(node, at), (count - at) * LINK_SIZE);
        set32(right->data + COUNT_PLACE, count - at);
    } else {
        for (uint32_t i = at; i < count; i++) {
            add_to_leaf(drive, right, i - at, btrfs_read_key(item_at(node, i)), data_at(node, i), size_at(node, i));
        }
    }
    set32(node->data + COUNT_PLACE, at);
    add_link(path->nodes[level + 1], path->slots[level + 1] + 1, count > at ? btrfs_read_key(right->data + NODE_HEADER) : key, right);
    return FAT_OK;
}

static enum FatResult split_leaf(struct FatVolume* volume, struct Root* root, struct Path* path, struct Key key) {
    const struct Btrfs* drive = volume->other_data;
    const struct Node* node = path->nodes[0];
    uint32_t count = count_of(node);
    uint32_t at = path->slots[0];

    // in the middle, unless it is a new one at the end or start
    if (at > 0 && at < count) {
        uint32_t half = leaf_size(drive) / 2;

        at = 1;
        while (at < count - 1 && leaf_size(drive) - end_of(drive, node, at + 1) + (at + 1) * ITEM_SIZE < half) {
            at++;
        }
    }
    return split(volume, root, path, 0, at, key);
}

// Go to where a key is or should be. Then there is this much room.
static enum FatResult go_to(struct FatVolume* volume, struct Root* root, struct Key key, uint32_t need, struct Path* path, bool* is_exact) {
    const struct Btrfs* drive = volume->other_data;

    while (true) {
        struct Node* node;
        bool is_ready = true;
        enum FatResult result = load_own(volume, root, NULL, 0, &node);

        for (uint32_t level = root->level; result == FAT_OK && level > 0; level--) {
            path->nodes[level] = node;
            if (count_of(node) == 0) {
                return FAT_DAMAGED;
            }
            if (need > 0 && count_of(node) >= most_links(drive) - 1) {
                result = split(volume, root, path, level, count_of(node) / 2, key);
                is_ready = false;
                break;
            }
            uint32_t slot = btrfs_count_until(node->data, LINK_SIZE, key);
            path->slots[level] = slot > 0 ? slot - 1 : 0;
            result = load_own(volume, root, node, path->slots[level], &node);
        }
        if (result != FAT_OK) {
            return result;
        }
        if (!is_ready) {
            continue;
        }

        uint32_t slot = btrfs_count_until(node->data, ITEM_SIZE, key);
        *is_exact = slot > 0 && btrfs_compare(btrfs_read_key(item_at(node, slot - 1)), key) == 0;
        path->nodes[0] = node;
        path->slots[0] = *is_exact ? slot - 1 : slot;
        if (free_in(drive, node) >= need) {
            return FAT_OK;
        }
        result = split_leaf(volume, root, path, key);
        if (result != FAT_OK) {
            return result;
        }
    }
}

// The links above have the first key of what is below.
static void fix_first_keys(const struct Root* root, const struct Path* path, uint32_t level) {
    struct Key key = btrfs_read_key(path->nodes[level]->data + NODE_HEADER);

    while (level < root->level && path->slots[level] == 0) {
        level++;
        btrfs_write_key(link_at(path->nodes[level], path->slots[level]), key);
    }
}

// ---- Removing nodes ----

// Take out a link, and also nodes that have nothing in them then.
static enum FatResult remove_link(struct FatVolume* volume, struct Root* root, struct Path* path, uint32_t level) {
    struct Node* node = path->nodes[level];
    enum FatResult result;

    take_link(node, path->slots[level]);
    if (count_of(node) == 0) {
        if (level < root->level) {
            result = drop_node(volume, root, node);
            return result == FAT_OK ? remove_link(volume, root, path, level + 1) : result;
        }
        struct Node* top;
        result = make_node(volume, root, 0, NULL, &top);
        if (result == FAT_OK) {
            root->address = top->address;
            root->changed = top->changed;
            root->level = 0;
            result = drop_node(volume, root, node);
        }
        return result;
    }
    if (path->slots[level] == 0) {
        fix_first_keys(root, path, level);
    }
    return FAT_OK;
}

// A top node with only one link isn't needed.
static enum FatResult lower(struct FatVolume* volume, struct Root* root) {
    while (root->level > 0) {
        struct Node* top;
        struct Node* next;
        enum FatResult result = load_own(volume, root, NULL, 0, &top);

        if (result != FAT_OK || count_of(top) > 1) {
            return result;
        }
        result = load_own(volume, root, top, 0, &next);
        if (result == FAT_OK) {
            root->address = next->address;
            root->changed = next->changed;
            root->level--;
            result = drop_node(volume, root, top);
        }
        if (result != FAT_OK) {
            return result;
        }
    }
    return FAT_OK;
}

// Put the items of a leaf with only few into the one next to it.
static enum FatResult merge(struct FatVolume* volume, struct Root* root, struct Path* path) {
    const struct Btrfs* drive = volume->other_data;
    struct Node* above = path->nodes[1];
    uint32_t left_slot = path->slots[1] > 0 ? path->slots[1] - 1 : 0;
    uint32_t other_slot = path->slots[1] > 0 ? left_slot : 1;
    struct Node* other;

    if (leaf_size(drive) - free_in(drive, path->nodes[0]) > leaf_size(drive) / 4 || count_of(above) < 2) {
        return FAT_OK;
    }
    const uint8_t* link = link_at(above, other_slot) + KEY_SIZE;
    enum FatResult result = btrfs_load_node(volume, get64(link), get64(link + 8), 0, &other);
    if (result != FAT_OK || leaf_size(drive) - free_in(drive, other) > leaf_size(drive) / 2) {
        return result;
    }
    result = load_own(volume, root, above, other_slot, &other);
    if (result != FAT_OK) {
        return result;
    }

    struct Node* left = path->slots[1] > 0 ? other : path->nodes[0];
    struct Node* right = path->slots[1] > 0 ? path->nodes[0] : other;
    for (uint32_t i = 0; i < count_of(right); i++) {
        add_to_leaf(drive, left, count_of(left), btrfs_read_key(item_at(right, i)), data_at(right, i), size_at(right, i));
    }
    path->slots[1] = left_slot + 1;
    result = drop_node(volume, root, right);
    return result == FAT_OK ? remove_link(volume, root, path, 1) : result;
}

// ---- Items ----

enum FatResult btrfs_put(struct FatVolume* volume, struct Root* root, struct Key key, const void* data, uint32_t size) {
    const struct Btrfs* drive = volume->other_data;
    struct Path path;
    bool is_exact;

    if (size > leaf_size(drive) - ITEM_SIZE) {
        return FAT_FULL;
    }
    enum FatResult result = go_to(volume, root, key, 0, &path, &is_exact);
    if (result != FAT_OK) {
        return result;
    }
    struct Node* node = path.nodes[0];
    uint32_t slot = path.slots[0];

    if (is_exact && size <= size_at(node, slot) + free_in(drive, node)) {
        int32_t by = (int32_t) size - (int32_t) size_at(node, slot);

        if (by != 0) {
            uint8_t* place = item_at(node, slot) + KEY_SIZE;

            move_data(drive, node, slot + 1, by);
            set32(place, get32(place) - by);
            set32(place + 4, size);
        }
        memcpy(data_at(node, slot), data, size);
        return FAT_OK;
    }
    if (is_exact) {
        take_from_leaf(drive, node, slot);
    }
    if (free_in(drive, node) < size + ITEM_SIZE) {
        result = go_to(volume, root, key, size + ITEM_SIZE, &path, &is_exact);
        if (result != FAT_OK) {
            return result;
        }
    }
    add_to_leaf(drive, path.nodes[0], path.slots[0], key, data, size);
    if (path.slots[0] == 0) {
        fix_first_keys(root, &path, 0);
    }
    return FAT_OK;
}

enum FatResult btrfs_remove(struct FatVolume* volume, struct Root* root, struct Key key) {
    const struct Btrfs* drive = volume->other_data;
    struct Path path;
    bool is_exact;
    enum FatResult result = go_to(volume, root, key, 0, &path, &is_exact);

    if (result != FAT_OK || !is_exact) {
        return result != FAT_OK ? result : FAT_DAMAGED;
    }
    take_from_leaf(drive, path.nodes[0], path.slots[0]);
    if (root->level == 0) {
        return FAT_OK;
    }
    if (count_of(path.nodes[0]) == 0) {
        result = drop_node(volume, root, path.nodes[0]);
        if (result == FAT_OK) {
            result = remove_link(volume, root, &path, 1);
        }
    } else {
        if (path.slots[0] == 0) {
            fix_first_keys(root, &path, 0);
        }
        result = merge(volume, root, &path);
    }
    return result == FAT_OK ? lower(volume, root) : result;
}
