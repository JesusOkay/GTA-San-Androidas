#!/usr/bin/env bash
set -euo pipefail

REMILL_COMMIT=66c488c9911fd9b368e4d0c9647d74239f8bba8b

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
src="$repo_root/.cache/remill"
platform_args=()
if [[ "$(uname -s)" == "Darwin" ]]; then
    LLVM_MAJOR="${LLVM_MAJOR:-22}"
    llvm_prefix="${LLVM_PREFIX:-$(brew --prefix "llvm@$LLVM_MAJOR")}"
    export MACOSX_DEPLOYMENT_TARGET=26.0
    platform_args+=("-DCMAKE_OSX_DEPLOYMENT_TARGET=26.0")
else
    LLVM_MAJOR="${LLVM_MAJOR:-23}"
    llvm_prefix="${LLVM_PREFIX:-/usr}"
fi

if [[ ! -d "$src/.git" ]]; then
    git init -q "$src"
    git -C "$src" remote add origin https://github.com/lifting-bits/remill.git
fi
if [[ "$(git -C "$src" rev-parse HEAD 2>/dev/null)" != "$REMILL_COMMIT" ]]; then
    git -C "$src" fetch -q --depth 1 origin "$REMILL_COMMIT"
    git -C "$src" checkout -q FETCH_HEAD
fi

# LLVM 23 removed Intrinsic::convert_from_fp16/convert_to_fp16 (23.1 release
# notes: fptrunc/fpext on half plus bitcast are the equivalents). Remill
# 66c488c still references them in lib/BC/Util.cpp, so builds with
# LLVM_MAJOR>=23 need this bounded patch. LLVM 22 keeps the previous branch
# untouched.
if [[ "$LLVM_MAJOR" -ge 23 ]]; then
    if ! grep -q "LLVM_VERSION_MAJOR >= 23" "$src/lib/BC/Util.cpp"; then
        git -C "$src" apply --unsafe-paths <<'REMILL_LLVM23_FP16_EOF'
--- a/lib/BC/Util.cpp
+++ b/lib/BC/Util.cpp
@@ -1933,6 +1933,11 @@

   switch (type->getTypeID()) {
     case llvm::Type::HalfTyID: {
+      llvm::Value *conv_args[] = {
+          ir.CreateCall(intrinsics.read_memory_16, args_2)};
+#if LLVM_VERSION_MAJOR >= 23
+      return ir.CreateBitCast(conv_args[0], type);
+#else
       llvm::Type *types[] = {llvm::Type::getFloatTy(context)};
 #if LLVM_VERSION_MAJOR >= 21
       auto converter = llvm::Intrinsic::getOrInsertDeclaration(
@@ -1941,9 +1946,8 @@
       auto converter = llvm::Intrinsic::getDeclaration(
           module, llvm::Intrinsic::convert_from_fp16, types);
 #endif  // LLVM_VERSION_MAJOR
-      llvm::Value *conv_args[] = {
-          ir.CreateCall(intrinsics.read_memory_16, args_2)};
       return ir.CreateFPTrunc(ir.CreateCall(converter, conv_args), type);
+#endif  // LLVM_VERSION_MAJOR
     }

     case llvm::Type::FloatTyID:
@@ -2116,6 +2120,9 @@
   auto type = val_to_store->getType();
   switch (type->getTypeID()) {
     case llvm::Type::HalfTyID: {
+#if LLVM_VERSION_MAJOR >= 23
+      args_3[2] = ir.CreateBitCast(val_to_store, llvm::Type::getInt16Ty(context));
+#else
       llvm::Type *types[] = {llvm::Type::getFloatTy(context)};
 #if LLVM_VERSION_MAJOR >= 21
       auto converter = llvm::Intrinsic::getOrInsertDeclaration(
@@ -2127,6 +2134,7 @@
       llvm::Value *conv_args[] = {
           ir.CreateFPExt(val_to_store, llvm::Type::getFloatTy(context))};
       args_3[2] = ir.CreateCall(converter, conv_args);
+#endif  // LLVM_VERSION_MAJOR

       return ir.CreateCall(intrinsics.write_memory_16, args_3);
     }
REMILL_LLVM23_FP16_EOF
    fi
fi

cmake -G Ninja -S "$src/dependencies" -B "$src/dependencies/build" \
    -DUSE_EXTERNAL_LLVM=ON "-DCMAKE_PREFIX_PATH:PATH=$llvm_prefix" \
    "-DCMAKE_C_COMPILER=$llvm_prefix/bin/clang" \
    "-DCMAKE_CXX_COMPILER=$llvm_prefix/bin/clang++" \
    "${platform_args[@]}"
cmake --build "$src/dependencies/build"

if [[ "$(uname -s)" == "Darwin" ]]; then
    platform_args+=("-DCMAKE_OSX_SYSROOT=$(xcrun --show-sdk-path)")
fi
cmake -G Ninja -S "$src" -B "$src/build" \
    "-DCMAKE_PREFIX_PATH:PATH=$src/dependencies/install;$llvm_prefix" \
    -DCMAKE_BUILD_TYPE=Release \
    "-DCMAKE_C_COMPILER=$llvm_prefix/bin/clang" \
    "-DCMAKE_CXX_COMPILER=$llvm_prefix/bin/clang++" \
    "${platform_args[@]}" \
    "-DCMAKE_INSTALL_PREFIX=$src/install" \
    -DREMILL_ENABLE_TESTING=OFF
cmake --build "$src/build"
cmake --install "$src/build"

echo "remill-lift: $src/install/bin/remill-lift-$LLVM_MAJOR"
