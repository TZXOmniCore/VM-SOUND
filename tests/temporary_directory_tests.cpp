#include "support/temporary_directory.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

TEST_CASE("Temporary test directories are exclusive, independent and cleaned up") {
    std::filesystem::path first_path;
    std::filesystem::path second_path;

    {
        vmsound::test::TemporaryDirectory first("vmsound-test-root");
        vmsound::test::TemporaryDirectory second("vmsound-test-root");

        first_path = first.path();
        second_path = second.path();

        REQUIRE(first_path != second_path);
        REQUIRE(std::filesystem::is_directory(first_path));
        REQUIRE(std::filesystem::is_directory(second_path));

#ifndef _WIN32
        const auto permissions = std::filesystem::status(first_path).permissions();
        const auto shared_permissions =
            std::filesystem::perms::group_all | std::filesystem::perms::others_all;
        REQUIRE((permissions & shared_permissions) == std::filesystem::perms::none);
#endif
    }

    REQUIRE_FALSE(std::filesystem::exists(first_path));
    REQUIRE_FALSE(std::filesystem::exists(second_path));
}

TEST_CASE("Temporary test directory prefixes cannot escape the temporary root") {
    vmsound::test::TemporaryDirectory directory("../../vmsound unsafe prefix");
    auto system_temporary_root = std::filesystem::temp_directory_path();
    if (system_temporary_root != system_temporary_root.root_path() &&
        system_temporary_root.filename().empty()) {
        system_temporary_root = system_temporary_root.parent_path();
    }
    system_temporary_root = system_temporary_root.lexically_normal();

    REQUIRE(directory.path().parent_path().lexically_normal() == system_temporary_root);
    REQUIRE(std::filesystem::is_directory(directory.path()));
}
