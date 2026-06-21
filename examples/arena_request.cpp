#include "universal_memory_pool/arena.hpp"

#include <iostream>
#include <string>

struct request_item {
    int id = 0;
    std::string payload;
};

int main() {
    ump::arena request_arena;
    auto* first = request_arena.make<request_item>(1, "headers");
    auto* second = request_arena.make<request_item>(2, "body");

    std::cout << first->id << ':' << first->payload << '\n';
    std::cout << second->id << ':' << second->payload << '\n';
    std::cout << "destructors=" << request_arena.destructor_record_count() << '\n';

    request_arena.reset();
    std::cout << "after_reset=" << request_arena.destructor_record_count() << '\n';
    return 0;
}
