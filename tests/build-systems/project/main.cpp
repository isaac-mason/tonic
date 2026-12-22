#include "answer.h"
#include "failure.h"

#include <iostream>
#include <thread>

int main() {
    std::string text;
    std::thread worker([&] { text = failure(answer()); });
    worker.join();
    std::cout << text << std::endl;
    return text == "caught 42" ? 0 : 1;
}
