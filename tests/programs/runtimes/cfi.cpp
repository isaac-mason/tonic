#include <stdio.h>

struct Shape {
    virtual void draw() { puts("shape"); }
};
struct Sound {
    virtual void play() { puts("sound"); }
};

int main(int count, char **) {
    Shape shape;
    Sound sound;
    void *volatile object = count > 1 ? static_cast<void *>(&sound) : static_cast<void *>(&shape);
    puts("called");
    fflush(stdout);
    static_cast<Shape *>(object)->draw();
    puts("returned");
    return 0;
}
