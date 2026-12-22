/* Authenticode state of a file for the Windows collection: the embedded signature, then
 * the catalogs installed on this machine. It says what the local verification answered,
 * not whether the file is good.
 *
 * Offline on purpose: no revocation check and WTD_CACHE_ONLY_URL_RETRIEVAL, so a chain
 * that needs a certificate this machine never saw comes out as an error, not as traffic. */
#include "inventory_win.h"

/* in this order: the others use its types */
#include <wincrypt.h>
#include <mscat.h>
#include <softpub.h>
#include <wintrust.h>

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define OFFLINE (WTD_REVOCATION_CHECK_NONE | WTD_CACHE_ONLY_URL_RETRIEVAL)
#define SIGNER_MAX 300

/* The name on the certificate that signed, from the state WinVerifyTrust left open. */
static wchar_t *signer_name(HANDLE state) {
    CRYPT_PROVIDER_DATA *data = WTHelperProvDataFromStateData(state);
    CRYPT_PROVIDER_SGNR *signer = data ? WTHelperGetProvSignerFromChain(data, 0, FALSE, 0) : NULL;
    CRYPT_PROVIDER_CERT *cert = signer ? WTHelperGetProvCertFromChain(signer, 0) : NULL;
    wchar_t *name;
    DWORD n;
    if (!cert || !cert->pCert) return NULL;
    n = CertGetNameStringW(cert->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, NULL, 0);
    name = (wchar_t *)win_alloc(NULL, ((size_t)n + 1) * sizeof(*name));
    name[0] = 0;
    CertGetNameStringW(cert->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, name, n);
    name[n] = 0;
    return name;
}

/* data holds the choice (file or catalog). *signer is new, or NULL. */
static LONG verify(WINTRUST_DATA *data, wchar_t **signer) {
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    LONG r;
    data->cbStruct = sizeof(*data);
    data->dwUIChoice = WTD_UI_NONE;
    data->fdwRevocationChecks = WTD_REVOKE_NONE;
    data->dwProvFlags = OFFLINE;
    data->dwStateAction = WTD_STATEACTION_VERIFY;
    /* A window handle that is not one: no user is present, so nothing may ask. */
    r = WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &action, data);
    *signer = data->hWVTStateData ? signer_name(data->hWVTStateData) : NULL;
    data->dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &action, data);
    return r;
}

static LONG verify_embedded(const wchar_t *path, HANDLE h, wchar_t **signer) {
    WINTRUST_FILE_INFO file;
    WINTRUST_DATA data;
    memset(&file, 0, sizeof(file));
    memset(&data, 0, sizeof(data));
    file.cbStruct = sizeof(file);
    file.pcwszFilePath = path;
    file.hFile = h;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    return verify(&data, signer);
}

typedef struct CatalogResult {
    int found; /* some catalog lists this file */
    DWORD error; /* the search itself failed */
    LONG status;
    wchar_t *signer;
} CatalogResult;

/* Every catalog that lists the file's digest in one algorithm, until one verifies. */
static void try_catalogs(const wchar_t *path, HANDLE h, const wchar_t *algorithm, CatalogResult *out) {
    HCATADMIN admin = NULL;
    HCATINFO info = NULL;
    BYTE digest[64];
    wchar_t tag[2 * sizeof(digest) + 1];
    DWORD size = sizeof(digest), i;
    if (!CryptCATAdminAcquireContext2(&admin, NULL, algorithm, NULL, 0)) {
        out->error = GetLastError();
        return;
    }
    if (!CryptCATAdminCalcHashFromFileHandle2(admin, h, &size, digest, 0)) {
        out->error = GetLastError();
        CryptCATAdminReleaseContext(admin, 0);
        return;
    }
    for (i = 0; i < size; ++i) swprintf(tag + 2 * i, 3, L"%02X", digest[i]);
    while (out->status != 0 && (info = CryptCATAdminEnumCatalogFromHash(admin, digest, size, 0, &info)) != NULL) {
        CATALOG_INFO where;
        WINTRUST_CATALOG_INFO cat;
        WINTRUST_DATA data;
        wchar_t *signer = NULL;
        LONG r;
        memset(&where, 0, sizeof(where));
        where.cbStruct = sizeof(where);
        if (!CryptCATCatalogInfoFromContext(info, &where, 0)) {
            out->error = GetLastError();
            continue;
        }
        memset(&cat, 0, sizeof(cat));
        memset(&data, 0, sizeof(data));
        cat.cbStruct = sizeof(cat);
        cat.pcwszCatalogFilePath = where.wszCatalogFile;
        cat.pcwszMemberTag = tag;
        cat.pcwszMemberFilePath = path;
        cat.hMemberFile = h;
        cat.pbCalculatedFileHash = digest;
        cat.cbCalculatedFileHash = size;
        cat.hCatAdmin = admin;
        data.dwUnionChoice = WTD_CHOICE_CATALOG;
        data.pCatalog = &cat;
        r = verify(&data, &signer);
        if (!out->found || r == 0) {
            free(out->signer);
            out->found = 1, out->status = r, out->signer = signer;
        } else {
            free(signer);
        }
    }
    if (info) CryptCATAdminReleaseCatalogContext(admin, info, 0);
    CryptCATAdminReleaseContext(admin, 0);
}

static int unsigned_error(LONG r) {
    return r == (LONG)TRUST_E_NOSIGNATURE || r == (LONG)TRUST_E_SUBJECT_FORM_UNKNOWN || r == (LONG)TRUST_E_PROVIDER_UNKNOWN;
}

static void describe(Str *detail, const char *source, LONG r, const wchar_t *signer) {
    static const struct {
        LONG code;
        const char *text;
    } names[] = {
        {(LONG)TRUST_E_BAD_DIGEST, "o conteúdo não confere"},
        {(LONG)TRUST_E_EXPLICIT_DISTRUST, "certificado bloqueado nesta máquina"},
        {(LONG)CERT_E_UNTRUSTEDROOT, "raiz não confiável"},
        {(LONG)CERT_E_CHAINING, "cadeia incompleta sem rede"},
        {(LONG)CERT_E_EXPIRED, "certificado vencido"},
        {(LONG)CERT_E_REVOKED, "certificado revogado"},
        {(LONG)TRUST_E_SUBJECT_NOT_TRUSTED, "não confiável"},
    };
    size_t i;
    if (r == 0) {
        str_fmt(detail, " assinatura=válida(%s)", source);
    } else {
        str_fmt(detail, " assinatura=inválida(%s, 0x%08lX", source, (unsigned long)r & 0xFFFFFFFFul);
        for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
            if (names[i].code == r) str_fmt(detail, ": %s", names[i].text);
        str_add(detail, ")");
    }
    if (signer && *signer) {
        str_add(detail, " assinante=");
        str_wide(detail, signer, wcslen(signer), SIGNER_MAX);
    }
}

void win_signature(const wchar_t *path, HANDLE h, Str *detail) {
    wchar_t *signer = NULL;
    CatalogResult cat = {0, 0, -1, NULL};
    LONG r = verify_embedded(path, h, &signer);
    if (r != 0) {
        try_catalogs(path, h, L"SHA256", &cat);
        if (cat.status != 0) try_catalogs(path, h, L"SHA1", &cat);
    }
    if (r == 0 || (!unsigned_error(r) && cat.status != 0)) describe(detail, "embutida", r, signer);
    else if (cat.found) describe(detail, "catálogo", cat.status, cat.signer);
    else if (cat.error) str_fmt(detail, " assinatura=indeterminada(erro %lu ao consultar os catálogos)", cat.error);
    else str_add(detail, " assinatura=ausente");
    free(signer), free(cat.signer);
}
