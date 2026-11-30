#include "catalog.hpp"
#include "chat.hpp"
#include "cli.hpp"

int main(int argc, char** argv) {
    return zaicli::run_cli(argc, argv, zaicli::chat_url, zaicli::models_url);
}
