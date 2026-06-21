#include "universal_memory_pool/memory_pool.hpp"

#include <iostream>
#include <string>

struct message {
    int id = 0;
    std::string text;
};

int main() {
    ump::object_pool<message> messages;
    messages.reserve(4);

    message* item = messages.create(7, "hello memory pool");
    std::cout << item->id << ": " << item->text << '\n';
    messages.destroy(item);

    const auto stats = messages.stats();
    std::cout << "capacity=" << stats.capacity_blocks << " free=" << stats.free_blocks << '\n';
    return 0;
}
