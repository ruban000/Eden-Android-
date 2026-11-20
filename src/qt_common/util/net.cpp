// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "qt_common/abstract/frontend.h"
#include "qt_common/util/net.h"

#include "common/logging.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>

#include <openssl/evp.h>

#ifdef YUZU_BUNDLED_OPENSSL
#include <openssl/cert.h>
#endif

#undef GetSaveFileName

import hydrocarbon;

namespace QtCommon::Net {

// Quick RAII wrapper around EVP_MD_CTX
// TODO: make common
inline void free_md_ctx(EVP_MD_CTX* c) {
    if (c) {
        EVP_MD_CTX_free(c);
    }
}

using RAII_MD_CTX = std::unique_ptr<EVP_MD_CTX, decltype(&free_md_ctx)>;

// Internal
static DownloadStatus downloadFileOnce(const std::string& url, std::string* write_data,
                                       std::optional<std::filesystem::path> path,
                                       std::optional<std::string> expected_hash,
                                       QtCommon::Frontend::QtProgressDialog* progress) {
    if (write_data)
        write_data->clear();

    // crypto init
    auto ctx = RAII_MD_CTX{EVP_MD_CTX_new(), &free_md_ctx};
    if (!ctx) {
        LOG_ERROR(Frontend, "Failed to initialize OpenSSL crypto context");
        QtCommon::Frontend::Critical(
            tr("Failed to initialize crypto context"),
            tr("OpenSSL failed to initialize its crypto context. Please try again later."));

        return DownloadStatus::UnknownFatal;
    }

    if (EVP_DigestInit_ex(ctx.get(), EVP_sha256(), NULL) != 1) {
        LOG_ERROR(Frontend, "Failed to initialize sha256 hasher");
        QtCommon::Frontend::Critical(
            tr("Failed to initialize SHA256 hash context"),
            tr("OpenSSL failed to initialize its SHA256 hash context. Please try again later."));

        return DownloadStatus::UnknownFatal;
    }

    // file
    std::ofstream file;
    bool write_failed = false;

    // write data if needed, update digest if needed
    const auto on_data = [&](std::string_view input) {
        if (write_data)
            write_data->operator+=(input);

        if (expected_hash)
            EVP_DigestUpdate(ctx.get(), input.data(), input.size());

        if (path) {
            try {
                file.write(input.data(), input.size());
            } catch (std::exception& e) {
                const std::string filename = path->filename().string();

                LOG_ERROR(Frontend, "Could not write {} bytes to file {}, error={}", input.size(),
                          filename, e.what());

                QtCommon::Frontend::Critical(
                    tr("Failed to save file"),
                    tr("Could not write to file %1.\nOS returned error: %2")
                        .arg(QString::fromStdString(filename), QString::fromUtf8(e.what())));

                write_failed = true;
                return false;
            }
        }

        return true;
    };

    // begin
    if (path) {
        LOG_INFO(Frontend, "Downloading {} to {}", url, path->string());

        file = std::ofstream(path->string(), std::ios::out | std::ios::binary);

        if (!file) {
            LOG_ERROR(Frontend, "Failed to open file {}", path->string());

            QtCommon::Frontend::Critical(tr("Failed to open file"),
                                         tr("Failed to open file %1 for writing. Ensure you have "
                                            "the necessary permissions and try again.")
                                             .arg(QString::fromStdString(path->string())));

            return DownloadStatus::UnknownFatal;
        }

        file.exceptions(std::ios::failbit | std::ios::badbit);
    } else {
        LOG_INFO(Frontend, "Downloading {}", url);
    }

    auto callback = [&progress, &on_data](const hydro::DownloadState& state) {
        if (!on_data(state.buffer))
            return false;

        if (!progress)
            return true;

        QGuiApplication::processEvents();
        if (state.content_length > 0)
            progress->setValue(int((state.bytes_received * 100) / state.content_length));

        return !progress->wasCanceled();
    };

    hydro::RequestOptions opts;
#ifdef YUZU_BUNDLED_OPENSSL
    opts.connect.cert = std::string{kCert};
#endif

    opts.connect.connectionTimeout = std::chrono::milliseconds{10000};
    opts.callback = callback;

    auto res = hydro::get(url, opts);

    if (progress && progress->wasCanceled()) {
        LOG_ERROR(Frontend, "URL {} download cancelled by user", url);

        if (path) {
            try {
                file.flush();
                file.close();

                std::filesystem::remove(path.value());
            } catch (...) {
            }
        }

        QtCommon::Frontend::Information(tr("Download cancelled"),
                                        tr("Download was cancelled by the user."));

        return DownloadStatus::Cancelled;
    } else if (!res) {
        LOG_ERROR(Frontend, "URL {} returned error {}", url, res.error());

        if (path) {
            std::error_code ec;
            std::filesystem::remove(path.value(), ec);
        }

        // this is retryable
        return DownloadStatus::NetworkError;
    } else if (res->status_code < hydro::Status::Ok ||
               res->status_code >= hydro::Status::MultipleChoices) {
        LOG_ERROR(Frontend, "URL {} returned status {}", url, res->status_code);

        // NB: this path (should) never write a file at all
        // This is included for completeness.
        if (path) {
            std::error_code ec;
            std::filesystem::remove(path.value(), ec);
        }

        // this is retryable
        return DownloadStatus::NetworkError;
    } else if (write_failed) {
        if (path) {
            std::error_code ec;
            std::filesystem::remove(path.value(), ec);
        }

        file.clear();

        // on_data already posted the dialog + log
        return DownloadStatus::IOError;
    }

    if (path) {
        try {
            file.flush();
            file.close();
        } catch (const std::exception& e) {
            std::error_code ec;
            std::filesystem::remove(path.value(), ec);

            LOG_WARNING(Frontend, "Could not commit to file {}, OS returned error {}",
                        path->string(), e.what());

            QtCommon::Frontend::Critical(
                tr("Failed to save file"),
                tr("Could not commit to file %1.\nOS returned error: %2")
                    .arg(QString::fromStdString(path->string()), QString::fromUtf8(e.what())));

            return DownloadStatus::IOError;
        }
    }

    // verify hash, if applicable
    if (expected_hash) {
        char output[65];
        unsigned char hash[EVP_MAX_MD_SIZE];
        unsigned int hash_len;

        EVP_DigestFinal_ex(ctx.get(), hash, &hash_len);

        for (unsigned int i = 0; i < hash_len; i++) {
            sprintf(output + (i * 2), "%02x", hash[i]);
        }
        output[hash_len * 2] = '\0';

        // TODO: sha512 support
        std::string actual = std::format("sha256:{}", output);
        auto expected = expected_hash.value();

        if (actual != expected) {
            LOG_ERROR(Frontend, "Hash mismatch, expected {}, got {}", expected, actual);

            if (path) {
                std::error_code ec;
                std::filesystem::remove(path.value(), ec);
            }

            // this is retryable
            return DownloadStatus::HashMismatch;
        }
    }

    return DownloadStatus::Success;
}

bool downloadFile(const std::string& url, std::string* out_data,
                  std::optional<std::filesystem::path> path,
                  std::optional<std::string> expected_hash,
                  QtCommon::Frontend::QtProgressDialog* progress, int max_attempts) {
    if (max_attempts <= 0) {
        QtCommon::Frontend::Critical(
            tr("No max attempts configured"),
            tr("A function attempted to call QtCommon::Net::downloadFile, but set the max attempts "
               "to zero. This is a no-op and should be reported upstream."));

        return false;
    }

    DownloadStatus res = DownloadStatus::Success;

    if (progress)
        progress->setLabelText(tr("Downloading..."));

    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        if (progress) {
            progress->setValue(0);
            progress->setMaximum(100);
        }

        switch (res = downloadFileOnce(url, out_data, path, expected_hash, progress)) {
        case DownloadStatus::NetworkError:
        case DownloadStatus::HashMismatch: {
            if (progress) {
                progress->setLabelText(
                    tr("Retrying (%1/%2)...").arg(attempt + 1).arg(max_attempts));
            }

            break;
        }
        case DownloadStatus::Success:
            return true;
        case DownloadStatus::Cancelled:
        case DownloadStatus::IOError:
        case DownloadStatus::UnknownFatal:
            return false;
        }
    }

    // retryables
    if (res == DownloadStatus::HashMismatch) {
        QtCommon::Frontend::Critical(
            tr("Verification failed"),
            tr("File was successfully downloaded, but did not match the expected sha256 hash. "
               "Check your logs for more information."));
    } else if (res == DownloadStatus::NetworkError) {
        QtCommon::Frontend::Critical(
            tr("Network Error"),
            tr("A network error occurred during download. Check your logs for more information."));
    }

    // caller handles progress close
    return false;
}

} // namespace QtCommon::Net