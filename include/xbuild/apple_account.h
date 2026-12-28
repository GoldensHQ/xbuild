#ifndef XBUILD_APPLE_ACCOUNT_H
#define XBUILD_APPLE_ACCOUNT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

int xbuild_apple_id_login(const char *apple_id, const char *password,
                          int save_password, const char *state_path, char *err,
                          size_t errlen);

char *xbuild_anisette_list_servers_json(char *err, size_t errlen);

int xbuild_anisette_check(const char *state_path, char *err, size_t errlen);

char *xbuild_developer_list_teams_json(const char *apple_id, const char *password,
                                       const char *state_path, char *err,
                                       size_t errlen);

int xbuild_developer_register_device(const char *apple_id, const char *password,
                                    const char *team_id, const char *udid,
                                    const char *state_path, char *err,
                                    size_t errlen);

int xbuild_developer_create_certificate(const char *apple_id, const char *password,
                                       const char *team_id,
                                       const char *machine_name,
                                       const char *out_dir, char *cert_path,
                                       size_t cert_cap, char *key_path,
                                       size_t key_cap, char *err, size_t errlen);

int xbuild_developer_revoke_certificate(const char *apple_id, const char *password,
                                       const char *team_id,
                                       const char *name_or_serial,
                                       const char *state_path, char *err,
                                       size_t errlen);

int xbuild_developer_prepare_profile(const char *apple_id, const char *password,
                                    const char *team_id, const char *bundle_id,
                                    const char *app_name, const char *out_dir,
                                    char *profile_path, size_t profile_cap,
                                    char *err, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif /* XBUILD_APPLE_ACCOUNT_H */
