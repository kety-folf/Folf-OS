// Made with the blowfish library of Python, like the Python version of Fluffchat does.
static const struct { const char* name; const char* text; const char* bytes; } from_python[] = {
    { "kety", "hi!", "3c1646352ece9d49e2ea1d47f1bd21886d1745427fc7af63b8734bec8269f171b31d46a9115cee53933a5446" },
    { "kety", "hi", "3c1646352ece9d49e2ea1d47f1bd21886d1745427fc7af63b8734bec8269f1717f6533f52c6dadac" },
    { "kety", "hello", "3c1646352ece9d49e2ea1d47f1bd21886d1745427fc7af63b8734bec8269f171cc3d79b2d180fe8df7e6c71f" },
    { "kety", "hello!", "3c1646352ece9d49e2ea1d47f1bd21886d1745427fc7af63b8734bec8269f171f7e6c71f13c1ef9e9e6dfde29d9711d1" },
    { "folf", "a", "3c1646352ece9d49e2ea1d47f1bd2188f5c842e7bd99eb80197af5a7238e5a4d7f7e8f8458b63c9f" },
    { "folf", "", "3c1646352ece9d49e2ea1d47f1bd2188f5c842e7bd99eb80197af5a7238e5a4d90486e7740d47368" },
    { "a", "The quick brown fox jumps over the lazy dog, and then again.", "3c1646352ece9d49e2ea1d47f1bd2188ce7803b43ba576afa5486a61eecfef7cc1d1d96fbea2358698e8e1c38816e4a5aae834dba0b3971ee865476425839c7269e98019176e4c18f43c760e7c047a31df22edf24f9a56a7a5897e7b117ac1b9fa3cb5327a6b12b6d255b060f627e3f8b94da182" },
};
static const char python_letters[] = "3c1646352ece9d49e2ea1d47f1bd21886d1745427fc7af633bf27943080941ab021fd5936d2aaab0ec3a5ddc5eaa00ca"; // "k\u00E9 <SEP>  \u00F6\U0001F98A!"
static const char other_key[] = "a better key 123!";
static const char python_other_key[] = "f102525b908cdc95485a7f94783d0ab88cf80befd3027fda389cee452dc4b01e3630fe29d13609b5390beac983e3ac5da43be2e8";
static const char longest_key[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRST";
static const char python_longest_key[] = "be7ba045ffa943d35b8dd6c4bbff7a1f1a31552cdf29728fcc3aa2406a06066f341880bea9658ae00a116dc64009439826fe278f";
