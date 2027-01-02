#include "date.h"

bool date_now(struct Date* date) {
    return system_call(71, (uint64_t) date, 0, 0) == 0;
}
