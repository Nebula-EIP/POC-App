/**
 * @file test_locale.cpp
 * @brief Loads the real translations (French) once, before any test runs.
 */

#include <gtest/gtest.h>

#include "i18n/translator.hpp"

namespace {

class LocaleEnvironment : public ::testing::Environment {
   public:
    void SetUp() override {
        auto &translator = i18n::Translator::GetInstance();
        ASSERT_GT(translator.LoadDirectory(NEBULA_LOCALES_DIR), 0U)
            << "No language found in " << NEBULA_LOCALES_DIR;
        ASSERT_TRUE(translator.SetLanguage("fr"));
    }
};

// Registered at static-initialization time, so it also works with gtest_main.
// gtest takes ownership of the object.
[[maybe_unused]] ::testing::Environment *const kLocaleEnvironment =
    ::testing::AddGlobalTestEnvironment(new LocaleEnvironment);

}  // namespace