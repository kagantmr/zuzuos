#include <stdio.h>

struct Shape {
    virtual ~Shape() { printf("~Shape\n"); }
    virtual int Area() const = 0;
};

struct Square : Shape {
    int side;
    explicit Square(int s) : side(s) {}
    int Area() const override { return side * side; }
};

struct Global {
    int value;
    Global() : value(42) {}
    ~Global() { printf("global destroyed\n"); }
};

static Global g_global;

int main()
{
    printf("global %d\n", g_global.value);
    Shape *shape = new Square(7);
    printf("area %d\n", shape->Area());
    delete shape;
    return 0;
}