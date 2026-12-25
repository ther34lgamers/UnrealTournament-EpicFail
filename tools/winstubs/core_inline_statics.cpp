// clang-cl vs MSVC: an inline member of a dllimport class (UObject::operator delete(void*, unsigned) in Core's headers) contains a
// function-local `static const TCHAR* __FUNC_NAME__`. MSVC keeps that local to the translation unit; clang-cl instead references it
// through Core.dll's import table, which does not export it, so the link fails with an undefined __imp_ symbol. Supply it here.
static const unsigned short* const FuncName = (const unsigned short*)L"UObject::operator delete";
extern "C" const void* const ImpFuncName __asm__("__imp_?__FUNC_NAME__@?3???3UObject@@SAXPAXI@Z@4QBGB") = &FuncName;
