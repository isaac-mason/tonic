package main

/*
#cgo linux LDFLAGS: -lm
#include <math.h>
#include <stdlib.h>

int caught(int value);
int fromC(int value);
static int answer(double square) { return fromC((int)sqrt(square)); }
*/
import "C"

import (
	"fmt"
	"os"
)

//export fromC
func fromC(value C.int) C.int { return C.caught(value) }

func main() {
	result := make(chan int)
	go func() { result <- int(C.answer(1764)) }()
	value := <-result
	fmt.Println("caught", value)
	if value != 42 {
		os.Exit(1)
	}
}
