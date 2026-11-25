// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/android/android_common.h"
#include "common/android/id_cache.h"
#include "common/assert.h"
#include "common/fs/fs_android.h"
#include "common/string_util.h"

namespace Common::FS::Android {

namespace {

jmethodID GetRequiredStaticMethod(JNIEnv* env, jclass clazz, const char* name, const char* sig) {
    const jmethodID id = env->GetStaticMethodID(clazz, name, sig);
    if (id == nullptr || env->ExceptionCheck()) {
        env->ExceptionClear();
    }
    return id;
}

jmethodID GetOptionalStaticMethod(JNIEnv* env, jclass clazz, const char* name, const char* sig) {
    const jmethodID id = env->GetStaticMethodID(clazz, name, sig);
    if (id == nullptr || env->ExceptionCheck()) {
        env->ExceptionClear();
        return nullptr;
    }
    return id;
}

} // Anonymous namespace

void RegisterCallbacks(JNIEnv* env, jclass clazz) {
    env->GetJavaVM(&g_jvm);
    native_library = clazz;

    s_get_parent_directory = GetRequiredStaticMethod(
        env, native_library, "getParentDirectory", "(Ljava/lang/String;)Ljava/lang/String;");
    s_get_filename = GetRequiredStaticMethod(env, native_library, "getFilename",
                                             "(Ljava/lang/String;)Ljava/lang/String;");
    s_get_size = GetRequiredStaticMethod(env, native_library, "getSize", "(Ljava/lang/String;)J");
    s_is_directory =
        GetRequiredStaticMethod(env, native_library, "isDirectory", "(Ljava/lang/String;)Z");
    s_file_exists = GetRequiredStaticMethod(env, native_library, "exists", "(Ljava/lang/String;)Z");
    s_open_content_uri = GetRequiredStaticMethod(env, native_library, "openContentUri",
                                                 "(Ljava/lang/String;Ljava/lang/String;)I");
    // Split XCI is optional at startup; without it, content:// multi-part dumps won't resolve.
    s_resolve_split_xci_part = GetOptionalStaticMethod(env, native_library, "resolveSplitXciPart",
                                                       "(Ljava/lang/String;I)Ljava/lang/String;");
    s_list_split_xci_part_paths =
        GetOptionalStaticMethod(env, native_library, "listSplitXciPartPaths",
                                "(Ljava/lang/String;)[Ljava/lang/String;");
}

void UnRegisterCallbacks() {
    s_get_parent_directory = nullptr;
    s_get_filename = nullptr;

    s_get_size = nullptr;
    s_is_directory = nullptr;
    s_file_exists = nullptr;

    s_open_content_uri = nullptr;
    s_resolve_split_xci_part = nullptr;
    s_list_split_xci_part_paths = nullptr;
}

bool IsContentUri(const std::string& path) {
    constexpr std::string_view prefix = "content://";
    if (path.size() < prefix.size()) [[unlikely]] {
        return false;
    }

    return path.find(prefix) == 0;
}

s32 OpenContentUri(const std::string& filepath, OpenMode openmode) {
    if (s_open_content_uri == nullptr)
        return -1;

    const char* mode = "";
    switch (openmode) {
    case OpenMode::Read:
        mode = "r";
        break;
    default:
        UNIMPLEMENTED();
        return -1;
    }
    auto env = Common::Android::GetEnvForThread();
    jstring j_filepath = Common::Android::ToJString(env, filepath);
    jstring j_mode = Common::Android::ToJString(env, mode);
    return env->CallStaticIntMethod(native_library, s_open_content_uri, j_filepath, j_mode);
}

u64 GetSize(const std::string& filepath) {
    if (s_get_size == nullptr) {
        return 0;
    }
    auto env = Common::Android::GetEnvForThread();
    return static_cast<u64>(env->CallStaticLongMethod(
        native_library, s_get_size,
        Common::Android::ToJString(Common::Android::GetEnvForThread(), filepath)));
}

bool IsDirectory(const std::string& filepath) {
    if (s_is_directory == nullptr) {
        return 0;
    }
    auto env = Common::Android::GetEnvForThread();
    return env->CallStaticBooleanMethod(
        native_library, s_is_directory,
        Common::Android::ToJString(Common::Android::GetEnvForThread(), filepath));
}

bool Exists(const std::string& filepath) {
    if (s_file_exists == nullptr) {
        return 0;
    }
    auto env = Common::Android::GetEnvForThread();
    return env->CallStaticBooleanMethod(
        native_library, s_file_exists,
        Common::Android::ToJString(Common::Android::GetEnvForThread(), filepath));
}

std::string GetParentDirectory(const std::string& filepath) {
    if (s_get_parent_directory == nullptr) {
        return "";
    }
    auto env = Common::Android::GetEnvForThread();
    jstring j_return = static_cast<jstring>(env->CallStaticObjectMethod(
        native_library, s_get_parent_directory, Common::Android::ToJString(env, filepath)));
    if (!j_return) {
        return {};
    }
    return Common::Android::GetJString(env, j_return);
}

std::string GetFilename(const std::string& filepath) {
    if (s_get_filename == nullptr) {
        return "";
    }
    auto env = Common::Android::GetEnvForThread();
    jstring j_return = static_cast<jstring>(env->CallStaticObjectMethod(
        native_library, s_get_filename, Common::Android::ToJString(env, filepath)));
    if (!j_return) {
        return {};
    }
    return Common::Android::GetJString(env, j_return);
}

std::string ResolveSplitXciPart(const std::string& filepath, u32 part_index) {
    if (s_resolve_split_xci_part == nullptr) {
        return {};
    }
    auto env = Common::Android::GetEnvForThread();
    jstring j_return = static_cast<jstring>(env->CallStaticObjectMethod(
        native_library, s_resolve_split_xci_part, Common::Android::ToJString(env, filepath),
        static_cast<jint>(part_index)));
    if (!j_return) {
        return {};
    }
    return Common::Android::GetJString(env, j_return);
}

std::vector<std::string> ListSplitXciPartPaths(const std::string& filepath) {
    if (s_list_split_xci_part_paths == nullptr) {
        return {};
    }
    auto env = Common::Android::GetEnvForThread();
    jobjectArray j_array = static_cast<jobjectArray>(env->CallStaticObjectMethod(
        native_library, s_list_split_xci_part_paths, Common::Android::ToJString(env, filepath)));
    if (j_array == nullptr) {
        return {};
    }
    const jsize length = env->GetArrayLength(j_array);
    std::vector<std::string> paths;
    paths.reserve(static_cast<std::size_t>(length));
    for (jsize i = 0; i < length; ++i) {
        auto j_str = static_cast<jstring>(env->GetObjectArrayElement(j_array, i));
        if (j_str != nullptr) {
            paths.push_back(Common::Android::GetJString(env, j_str));
        }
    }
    return paths;
}

} // namespace Common::FS::Android
