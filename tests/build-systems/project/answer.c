#include "answer.h"

#include <math.h>

static volatile double square = 1764.0;

int answer(void) {
    return (int)sqrt(square);
}
