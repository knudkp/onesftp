/*
 * OneSFTP - tls.c : TLS via Windows Schannel (til FTPS)
 * (c) 2026 Knud Kjølhede Petersen
 */
#define LOG_CAT LC_CONN
#define CERT_CHAIN_PARA_HAS_EXTRA_FIELDS   /* dwUrlRetrievalTimeout */
#include "onesftp.h"
#include <subauth.h>
#define SCHANNEL_USE_BLACKLISTS
#include <schannel.h>
#include <wincrypt.h>
#include <winhttp.h>

#define TLS_IN  (64 * 1024)

struct Tls {
    SOCKET s;
    CredHandle *cred;
    CtxtHandle ctx;
    int hasctx, ready, eof;
    SecPkgContext_StreamSizes sizes;
    wchar_t host[256];
    char in[TLS_IN];
    int inlen;
    char plain[TLS_IN];
    int plen, ppos;
    char *outbuf;
};

#define ISC_FLAGS (ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY | \
                   ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM | ISC_REQ_EXTENDED_ERROR | ISC_REQ_MANUAL_CRED_VALIDATION)

static void sserr(SECURITY_STATUS ss, char *err, int errn)
{
    const char *m;
    switch ((unsigned long)ss) {
    case (unsigned long)SEC_E_ILLEGAL_MESSAGE:     m = "serveren afviste TLS-forhandlingen"; break;
    case (unsigned long)SEC_E_ALGORITHM_MISMATCH:  m = "ingen fælles krypteringsalgoritme"; break;
    case (unsigned long)SEC_E_UNSUPPORTED_FUNCTION: m = "TLS-versionen understøttes ikke"; break;
    case (unsigned long)SEC_E_INTERNAL_ERROR:      m = "intern Schannel-fejl"; break;
    case (unsigned long)SEC_E_UNTRUSTED_ROOT:      m = "certifikatet er ikke betroet"; break;
    case (unsigned long)SEC_E_CERT_EXPIRED:        m = "certifikatet er udløbet"; break;
    case (unsigned long)SEC_E_WRONG_PRINCIPAL:     m = "certifikatet passer ikke til værtsnavnet"; break;
    default: m = NULL;
    }
    if (m) snprintf(err, errn, "TLS-fejl: %s (0x%08lX)", m, (unsigned long)ss);
    else snprintf(err, errn, "TLS-fejl 0x%08lX", (unsigned long)ss);
}

static int g_allow13 = 1, g_only13, g_strictRev;
void tls_set13(int on) { g_allow13 = on; }
void tls_set_policy(int only13, int strictRev) { g_only13 = only13; g_strictRev = strictRev; if (only13) g_allow13 = 1; }

/* TLS-versioner til WinHTTP (WebDAV, S3, Azure, HTTP): som FTPS. Kun TLS 1.3, hvis det er valgt –
   kan Windows ikke det, afvises forbindelsen hellere end at bruge en ældre version. */
int winhttp_tls_setup(void *ses)
{
    DWORD prot = g_only13 ? WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
                          : (g_allow13 ? WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
                                       : WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2);
    if (WinHttpSetOption((HINTERNET)ses, WINHTTP_OPTION_SECURE_PROTOCOLS, &prot, sizeof prot)) return 0;
    if (g_only13) return -1;
    prot = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;                 /* ældre Windows uden TLS 1.3 i WinHTTP */
    return WinHttpSetOption((HINTERNET)ses, WINHTTP_OPTION_SECURE_PROTOCOLS, &prot, sizeof prot) ? 0 : 0;
}

/* TLS 1.3 (+1.2) via SCH_CREDENTIALS på Windows 10/11 – ellers TLS 1.2 via den ældre struktur.
   TLS 1.0/1.1 og SSL er altid slået fra. */
int tls_cred(CredHandle *cred)
{
    TimeStamp ts;
    if (g_allow13) {
        TLS_PARAMETERS tp;
        memset(&tp, 0, sizeof tp);
        tp.grbitDisabledProtocols = SP_PROT_SSL2_CLIENT | SP_PROT_SSL3_CLIENT | SP_PROT_TLS1_0_CLIENT | SP_PROT_TLS1_1_CLIENT;
        SCH_CREDENTIALS sc;
        memset(&sc, 0, sizeof sc);
        sc.dwVersion = SCH_CREDENTIALS_VERSION;
        sc.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO;
        sc.cTlsParameters = 1;
        sc.pTlsParameters = &tp;
        if (g_only13) tp.grbitDisabledProtocols |= SP_PROT_TLS1_2_CLIENT;     /* kun TLS 1.3 */
        if (AcquireCredentialsHandleW(NULL, (LPWSTR)UNISP_NAME_W, SECPKG_CRED_OUTBOUND, NULL, &sc, NULL, NULL, cred, &ts) == SEC_E_OK)
            return 0;
        if (g_only13) {
            applogx(LC_SECURITY, LOG_ERR, "TLS 1.3 er ikke tilgængelig på denne pc, og \"Kun TLS 1.3\" er valgt – forbindelsen afvises");
            return -1;
        }
        applog("TLS 1.3 er ikke tilgængelig her – bruger TLS 1.2");
    }
    SCHANNEL_CRED sc;
    memset(&sc, 0, sizeof sc);
    sc.dwVersion = SCHANNEL_CRED_VERSION;
    sc.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
    sc.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS;
    SECURITY_STATUS ss = AcquireCredentialsHandleW(NULL, (LPWSTR)UNISP_NAME_W, SECPKG_CRED_OUTBOUND, NULL, &sc,
                                                   NULL, NULL, cred, &ts);
    if (ss != SEC_E_OK) {      /* meget gamle systemer/Wine: lad Windows vælge */
        sc.grbitEnabledProtocols = 0;
        ss = AcquireCredentialsHandleW(NULL, (LPWSTR)UNISP_NAME_W, SECPKG_CRED_OUTBOUND, NULL, &sc, NULL, NULL, cred, &ts);
    }
    return ss == SEC_E_OK ? 0 : -1;
}

Tls *tls_new(SOCKET s, CredHandle *cred, const char *host)
{
    Tls *t = calloc(1, sizeof *t);
    t->s = s;
    t->cred = cred;
    u2wb(host, t->host, 256);
    return t;
}

static int send_token(Tls *t, SecBuffer *b)
{
    int r = 0;
    if (b->cbBuffer && b->pvBuffer) r = sock_send_all(t->s, b->pvBuffer, (int)b->cbBuffer);
    if (b->pvBuffer) FreeContextBuffer(b->pvBuffer);
    b->pvBuffer = NULL;
    b->cbBuffer = 0;
    return r;
}

int tls_hs_begin(Tls *t, char *err, int errn)
{
    SecBuffer ob = {0, SECBUFFER_TOKEN, NULL};
    SecBufferDesc od = {SECBUFFER_VERSION, 1, &ob};
    DWORD of;
    SECURITY_STATUS ss = InitializeSecurityContextW(t->cred, NULL, t->host, ISC_FLAGS, 0, 0, NULL, 0, &t->ctx,
                                                    &od, &of, NULL);
    if (ss != SEC_I_CONTINUE_NEEDED) { sserr(ss, err, errn); return -1; }
    t->hasctx = 1;
    if (send_token(t, &ob)) { snprintf(err, errn, "TLS: kunne ikke sende ClientHello"); return -1; }
    return 0;
}

int tls_hs_finish(Tls *t, char *err, int errn)
{
    int need = t->inlen == 0;
    for (;;) {
        if (need) {
            if (t->inlen >= TLS_IN) { snprintf(err, errn, "TLS: for stor handshake-pakke"); return -1; }
            int r = recv(t->s, t->in + t->inlen, TLS_IN - t->inlen, 0);
            if (r <= 0) { snprintf(err, errn, "TLS: serveren lukkede forbindelsen under handshake"); return -1; }
            t->inlen += r;
        }
        SecBuffer ib[2] = {{(unsigned long)t->inlen, SECBUFFER_TOKEN, t->in}, {0, SECBUFFER_EMPTY, NULL}};
        SecBufferDesc id = {SECBUFFER_VERSION, 2, ib};
        SecBuffer ob[3] = {{0, SECBUFFER_TOKEN, NULL}, {0, SECBUFFER_ALERT, NULL}, {0, SECBUFFER_EMPTY, NULL}};
        SecBufferDesc od = {SECBUFFER_VERSION, 3, ob};
        DWORD of;
        SECURITY_STATUS ss = InitializeSecurityContextW(t->cred, &t->ctx, t->host, ISC_FLAGS, 0, 0, &id, 0, NULL,
                                                        &od, &of, NULL);
        if (ss == SEC_E_INCOMPLETE_MESSAGE) { need = 1; continue; }
        send_token(t, &ob[0]);
        if (ob[1].pvBuffer) FreeContextBuffer(ob[1].pvBuffer);
        if (ss == SEC_E_OK || ss == SEC_I_CONTINUE_NEEDED || ss == SEC_I_INCOMPLETE_CREDENTIALS) {
            if (ib[1].BufferType == SECBUFFER_EXTRA && ib[1].cbBuffer) {
                memmove(t->in, t->in + (t->inlen - ib[1].cbBuffer), ib[1].cbBuffer);
                t->inlen = (int)ib[1].cbBuffer;
                need = 0;
            } else {
                t->inlen = 0;
                need = 1;
            }
            if (ss == SEC_E_OK) {
                QueryContextAttributesW(&t->ctx, SECPKG_ATTR_STREAM_SIZES, &t->sizes);
                free(t->outbuf);
                t->outbuf = malloc(t->sizes.cbHeader + t->sizes.cbMaximumMessage + t->sizes.cbTrailer + 64);
                t->ready = 1;
                return 0;
            }
            if (ss == SEC_I_INCOMPLETE_CREDENTIALS) need = 0;
            continue;
        }
        sserr(ss, err, errn);
        return -1;
    }
}

int tls_send(Tls *t, const char *buf, int len)
{
    int sent = 0;
    while (sent < len) {
        int n = len - sent;
        if (n > (int)t->sizes.cbMaximumMessage) n = (int)t->sizes.cbMaximumMessage;
        char *m = t->outbuf;
        memcpy(m + t->sizes.cbHeader, buf + sent, n);
        SecBuffer b[4] = {
            {t->sizes.cbHeader, SECBUFFER_STREAM_HEADER, m},
            {(unsigned long)n, SECBUFFER_DATA, m + t->sizes.cbHeader},
            {t->sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, m + t->sizes.cbHeader + n},
            {0, SECBUFFER_EMPTY, NULL}};
        SecBufferDesc d = {SECBUFFER_VERSION, 4, b};
        if (EncryptMessage(&t->ctx, 0, &d, 0) != SEC_E_OK) return -1;
        if (sock_send_all(t->s, m, (int)(b[0].cbBuffer + b[1].cbBuffer + b[2].cbBuffer))) return -1;
        sent += n;
    }
    return 0;
}

int tls_pending(Tls *t)
{
    return (t->plen > t->ppos) || t->inlen > 0;
}

int tls_recv(Tls *t, char *buf, int len)
{
    for (;;) {
        if (t->plen > t->ppos) {
            int n = t->plen - t->ppos;
            if (n > len) n = len;
            memcpy(buf, t->plain + t->ppos, n);
            t->ppos += n;
            return n;
        }
        if (t->eof) return 0;
        if (t->inlen > 0) {
            SecBuffer b[4] = {{(unsigned long)t->inlen, SECBUFFER_DATA, t->in}, {0, SECBUFFER_EMPTY, NULL},
                              {0, SECBUFFER_EMPTY, NULL}, {0, SECBUFFER_EMPTY, NULL}};
            SecBufferDesc d = {SECBUFFER_VERSION, 4, b};
            SECURITY_STATUS ss = DecryptMessage(&t->ctx, &d, 0, NULL);
            if (ss == SEC_E_OK || ss == SEC_I_RENEGOTIATE || ss == SEC_I_CONTEXT_EXPIRED) {
                t->plen = t->ppos = 0;
                SecBuffer *extra = NULL;
                for (int i = 1; i < 4; i++) {
                    if (b[i].BufferType == SECBUFFER_DATA && b[i].cbBuffer) {
                        memcpy(t->plain, b[i].pvBuffer, b[i].cbBuffer);
                        t->plen = (int)b[i].cbBuffer;
                    }
                    if (b[i].BufferType == SECBUFFER_EXTRA && b[i].cbBuffer) extra = &b[i];
                }
                if (extra) {
                    memmove(t->in, extra->pvBuffer, extra->cbBuffer);
                    t->inlen = (int)extra->cbBuffer;
                } else t->inlen = 0;
                if (ss == SEC_I_CONTEXT_EXPIRED || (ss == SEC_E_OK && t->plen == 0 && !extra)) {
                    /* close_notify fra serveren: svar med vores egen (nogle servere venter på den) */
                    tls_shutdown(t);
                    t->eof = 1;
                    continue;
                }
                if (ss == SEC_I_RENEGOTIATE) {   /* TLS 1.3 nøgleopdatering / ticket */
                    char e[128];
                    int save = t->inlen;
                    (void)save;
                    if (tls_hs_finish(t, e, sizeof e)) return -1;
                }
                continue;
            }
            if (ss != SEC_E_INCOMPLETE_MESSAGE) return -1;
        }
        if (t->inlen >= TLS_IN) return -1;
        int r = recv(t->s, t->in + t->inlen, TLS_IN - t->inlen, 0);
        if (r == 0) { t->eof = 1; return 0; }
        if (r < 0) return -1;
        t->inlen += r;
    }
}

void tls_shutdown(Tls *t)
{
    if (!t || !t->ready) return;
    DWORD type = SCHANNEL_SHUTDOWN;
    SecBuffer b = {sizeof type, SECBUFFER_TOKEN, &type};
    SecBufferDesc d = {SECBUFFER_VERSION, 1, &b};
    if (ApplyControlToken(&t->ctx, &d) != SEC_E_OK) return;
    SecBuffer ob = {0, SECBUFFER_TOKEN, NULL};
    SecBufferDesc od = {SECBUFFER_VERSION, 1, &ob};
    DWORD of;
    InitializeSecurityContextW(t->cred, &t->ctx, t->host, ISC_FLAGS, 0, 0, NULL, 0, NULL, &od, &of, NULL);
    send_token(t, &ob);
    t->ready = 0;
}

void tls_free(Tls *t)
{
    if (!t) return;
    if (t->hasctx) DeleteSecurityContext(&t->ctx);
    free(t->outbuf);
    free(t);
}

const char *tls_info(Tls *t, char *out, int n)
{
    SecPkgContext_ConnectionInfo ci;
    out[0] = 0;
    if (QueryContextAttributesW(&t->ctx, SECPKG_ATTR_CONNECTION_INFO, &ci) == SEC_E_OK) {
        const char *v = "TLS";
        if (ci.dwProtocol & SP_PROT_TLS1_2_CLIENT) v = "TLS 1.2";
#ifdef SP_PROT_TLS1_3_CLIENT
        else if (ci.dwProtocol & SP_PROT_TLS1_3_CLIENT) v = "TLS 1.3";
#endif
        else if (ci.dwProtocol & SP_PROT_TLS1_1_CLIENT) v = "TLS 1.1";
        else if (ci.dwProtocol & SP_PROT_TLS1_0_CLIENT) v = "TLS 1.0";
        snprintf(out, n, "%s, %lu-bit", v, (unsigned long)ci.dwCipherStrength);
    }
    return out;
}

/* Fælles certifikatkontrol (FTPS og WebDAV). Returnerer 0 hvis gyldigt, 1 + problem, eller 2 hvis
   certifikatet er tilbagekaldt (så må det heller ikke godkendes manuelt). */
int cert_check(PCCERT_CONTEXT cert, const wchar_t *host, char *problem, int pn, char *fp, int fpn, char *desc, int dn)
{
    problem[0] = fp[0] = desc[0] = 0;
    unsigned char h[32];
    char b[64];
    sha256(cert->pbCertEncoded, cert->cbCertEncoded, h);
    b64enc(h, 32, b, 1);
    snprintf(fp, fpn, "SHA256:%s", b);

    wchar_t subj[256] = L"", iss[256] = L"";
    CertGetNameStringW(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, subj, 256);
    CertGetNameStringW(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, CERT_NAME_ISSUER_FLAG, NULL, iss, 256);
    SYSTEMTIME st;
    FileTimeToSystemTime(&cert->pCertInfo->NotAfter, &st);
    char *su = w2u(subj), *iu = w2u(iss);
    snprintf(desc, dn, "Udstedt til: %s\nUdstedt af: %s\nGyldig til: %02d-%02d-%04d", su, iu, st.wDay, st.wMonth,
             st.wYear);
    free(su);
    free(iu);

    int res = 0;
    CERT_CHAIN_PARA cp;
    memset(&cp, 0, sizeof cp);
    cp.cbSize = sizeof cp;
    cp.dwUrlRetrievalTimeout = 5000;                 /* tilbagekaldelse: højst 5 sek. i alt */
    PCCERT_CHAIN_CONTEXT chain = NULL;
    /* tjek også, om certifikatet er tilbagekaldt (OCSP/CRL hos udstederen). Kan det ikke afgøres (offline,
       intern CA), bruges certifikatet stadig ("blød" kontrol som i browsere) – men et tilbagekaldt afvises. */
    if (!CertGetCertificateChain(NULL, cert, NULL, cert->hCertStore, &cp,
                                 CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT | CERT_CHAIN_REVOCATION_ACCUMULATIVE_TIMEOUT, NULL,
                                 &chain)) {
        snprintf(problem, pn, "Certifikatkæden kunne ikke bygges");
        return 1;
    }
    if (chain->TrustStatus.dwErrorStatus & CERT_TRUST_IS_REVOKED) {   /* tilbagekaldt: kan ALDRIG godkendes */
        snprintf(problem, pn, "Certifikatet er tilbagekaldt af udstederen");
        CertFreeCertificateChain(chain);
        return 2;
    }
    if (g_strictRev && (chain->TrustStatus.dwErrorStatus & (CERT_TRUST_REVOCATION_STATUS_UNKNOWN | CERT_TRUST_IS_OFFLINE_REVOCATION))) {
        /* streng kontrol (Indstillinger → Sikkerhed): ukendt status godtages ikke */
        snprintf(problem, pn, "Det kunne ikke kontrolleres, om certifikatet er tilbagekaldt (udstederens OCSP/CRL svarer ikke), "
                              "og streng kontrol er slået til");
        CertFreeCertificateChain(chain);
        return 2;
    }
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA sp;
    memset(&sp, 0, sizeof sp);
    sp.cbSize = sizeof sp;
    sp.dwAuthType = AUTHTYPE_SERVER;
    sp.pwszServerName = (wchar_t *)host;
    CERT_CHAIN_POLICY_PARA pp;
    memset(&pp, 0, sizeof pp);
    pp.cbSize = sizeof pp;
    pp.dwFlags = CERT_CHAIN_POLICY_IGNORE_ALL_REV_UNKNOWN_FLAGS;   /* ukendt status: ok; tilbagekaldt: fejl */
    pp.pvExtraPolicyPara = &sp;
    CERT_CHAIN_POLICY_STATUS ps;
    memset(&ps, 0, sizeof ps);
    ps.cbSize = sizeof ps;
    if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain, &pp, &ps) || ps.dwError) {
        const char *m;
        switch ((unsigned long)ps.dwError) {
        case (unsigned long)CERT_E_CN_NO_MATCH:   m = "Certifikatets navn passer ikke til værtsnavnet"; break;
        case (unsigned long)CERT_E_UNTRUSTEDROOT: m = "Certifikatet er udstedt af en ukendt/ikke-betroet udsteder (fx selvsigneret)"; break;
        case (unsigned long)CERT_E_EXPIRED:       m = "Certifikatet er udløbet eller endnu ikke gyldigt"; break;
        case (unsigned long)CERT_E_REVOKED:       m = "Certifikatet er tilbagekaldt"; break;
        case (unsigned long)CERT_E_CHAINING:      m = "Certifikatkæden er ufuldstændig"; break;
        default: m = "Certifikatet kunne ikke verificeres";
        }
        snprintf(problem, pn, "%s (0x%08lX)", m, (unsigned long)ps.dwError);
        res = (unsigned long)ps.dwError == (unsigned long)CERT_E_REVOKED ? 2 : 1;
    }
    CertFreeCertificateChain(chain);
    return res;
}

/* Returnerer 0 hvis certifikatet er gyldigt; ellers 1 og en beskrivelse af problemet. */
int tls_verify(Tls *t, char *problem, int pn, char *fp, int fpn, char *desc, int dn)
{
    PCCERT_CONTEXT cert = NULL;
    problem[0] = fp[0] = desc[0] = 0;
    if (QueryContextAttributesW(&t->ctx, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &cert) != SEC_E_OK || !cert) {
        snprintf(problem, pn, "Serveren sendte intet certifikat");
        return 1;
    }
    int r = cert_check(cert, t->host, problem, pn, fp, fpn, desc, dn);
    CertFreeCertificateContext(cert);
    return r;
}

/* WinHTTP (WebDAV, S3, Azure) tjekker ikke selv, om et certifikat er tilbagekaldt – det gør vi her én
   gang pr. forbindelse. 1 = tilbagekaldt (afvis), 0 = ok eller ikke https. */
int winhttp_cert_revoked(HINTERNET r)
{
    PCCERT_CONTEXT cert = NULL;
    DWORD sz = sizeof cert;
    if (!WinHttpQueryOption(r, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &sz) || !cert) return 0;
    char prob[256], fp[96], desc[512];
    int res = cert_check(cert, NULL, prob, sizeof prob, fp, sizeof fp, desc, sizeof desc);
    CertFreeCertificateContext(cert);
    return res == 2;
}
