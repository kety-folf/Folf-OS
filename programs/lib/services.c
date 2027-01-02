#include "services.h"
#include "files.h"
#include "words.h"

// These numbers are explained in src/impl/kernel/system_calls.c.
#define CALL_SERVICE 72
#define CALL_SERVICE_CHANGE 73
#define CALL_IS_STOP_WANTED 74

// As in src/impl/kernel/service_command.c
struct ServiceRequest {
    uint32_t action;
    char name[SERVICE_NAME_SIZE];
    char line[SERVICE_LINE_SIZE];
    char problem[SERVICE_MESSAGE_SIZE];
};

bool stop_is_wanted() {
    return system_call(CALL_IS_STOP_WANTED, 0, 0, 0) == 1;
}

int services_list(struct ServiceInfo services[SERVICES_MOST]) {
    int count = 0;

    while (count < SERVICES_MOST && system_call(CALL_SERVICE, count, (uint64_t) &services[count], sizeof(services[0])) == 1) {
        count++;
    }
    return count;
}

const char* services_change(enum ServiceAction action, const char* name, const char* line) {
    static struct ServiceRequest request;

    memset(&request, 0, sizeof(request));
    request.action = action;
    add_text(request.name, sizeof(request.name), name);
    add_text(request.line, sizeof(request.line), line != NULL ? line : "");
    int64_t result = system_call(CALL_SERVICE_CHANGE, (uint64_t) &request, sizeof(request), 0);
    return result == 0 ? NULL : result == 1 ? request.problem : problem_name(result);
}
