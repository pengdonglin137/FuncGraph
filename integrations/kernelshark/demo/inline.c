__attribute__((noinline, section(".demo_child")))
int read_value(unsigned slot)
{
    static const int values[] = {17, 29, 43, 59};
    return values[slot & 3];
}

static inline __attribute__((always_inline))
int decode(unsigned header)
{
    unsigned slot = header >> 4;
    return read_value(slot);
}

static inline __attribute__((always_inline))
int prepare(unsigned input)
{
    return decode(input ^ 0x5a);
}

int root(unsigned input)
{
    return prepare(input) + 1;
}
