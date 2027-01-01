#include "accounts.h"

// These numbers are explained in src/impl/kernel/system_calls.c.
#define CALL_ACCOUNTS 46
#define CALL_ACCOUNT_CHANGE 47

int accounts_get(struct AccountItem accounts[ACCOUNTS_MOST]) {
    return system_call(CALL_ACCOUNTS, (uint64_t) accounts, ACCOUNTS_MOST, 0);
}

int64_t accounts_change(enum AccountAction action, struct AccountChange* change) {
    return system_call(CALL_ACCOUNT_CHANGE, action, (uint64_t) change, 0);
}
