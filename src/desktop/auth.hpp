#ifndef WINLINUX_DESKTOP_AUTH_HPP
#define WINLINUX_DESKTOP_AUTH_HPP

#include "base.hpp"

#include <stddef.h>
#include <stdint.h>

namespace desktop {

struct UserAccount {
    ui::String username;
    ui::String display_name;
    bool password_required = false;
};

/* Pluggable authentication backend (swappable for /etc/shadow in Phase 12.1). */
class AuthBackend {
  public:
    virtual ~AuthBackend() = default;
    virtual size_t user_count() const = 0;
    virtual const UserAccount *user_at(size_t index) const = 0;
    virtual bool authenticate(const char *username, const char *password) const = 0;
};

/* Local file-backed authentication reading /etc/winlinux-auth.conf ("user:display:salt:sha256"). */
class LocalAuthBackend : public AuthBackend {
  public:
    LocalAuthBackend();

    bool load_file(const char *path);
    void load_default(const char *override_path = nullptr);

    size_t user_count() const override { return records_.size(); }
    const UserAccount *user_at(size_t index) const override;
    bool authenticate(const char *username, const char *password) const override;

    /* Computes lowercase 64-hex SHA-256 of "salt:password" (or password when salt empty). */
    static ui::String hash_password_hex(const char *salt, const char *password);

  private:
    struct Record {
        UserAccount info;
        ui::String salt;
        ui::String sha256_hex;
    };

    ui::Vec<Record> records_;
};

} // namespace desktop

#endif
