#include <jq.h>

#include <math.h>
#include <stdio.h>

int main(void) {
    jq_state *state = jq_init();
    if (state == NULL || !jq_compile(state, "pow(10; .value)")) return 1;
    jq_start(state, jv_parse("{\"value\": 2.0}"), 0);
    jv result = jq_next(state);
    if (!jv_is_valid(result) || jv_number_value(result) != 100) return 1;
    jv_free(result);
    jq_teardown(&state);
    puts("jq shared 100");
    return 0;
}
