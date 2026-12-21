#include "totp_internal.h"
#include "totp_diagnostic.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define TEXT(s) ((totp_text_t){s, sizeof(s) - 1})

static void test_vectors(void)
{
    // Public test vectors, not account credentials.
    const char *keys[] = {
        "12345678901234567890",
        "12345678901234567890123456789012",
        "1234567890123456789012345678901234567890123456789012345678901234",
    };
    const int64_t times[] = {59, 1111111109, 1111111111, 1234567890, 2000000000, 20000000000LL};
    const char *expected[][3] = {
        {"94287082", "46119246", "90693936"},
        {"07081804", "68084774", "25091201"},
        {"14050471", "67062674", "99943326"},
        {"89005924", "91819424", "93441116"},
        {"69279037", "90698825", "38618901"},
        {"65353130", "77737706", "47863826"},
    };
    totp_account_t account = {.digits=8, .period=30};
    char code[9];
    for (unsigned alg=0; alg<3; alg++) {
        account.algorithm = alg;
        account.secret_length = strlen(keys[alg]);
        memcpy(account.secret, keys[alg], account.secret_length);
        for (size_t i=0; i<sizeof(times)/sizeof(times[0]); i++) {
            assert(totp_counter_code(&account, times[i]/30, code)==TOTP_OK);
            assert(strcmp(code,expected[i][alg])==0);
        }
    }
    account.algorithm=TOTP_SHA1;
    account.digits=6;
    account.secret_length=strlen(keys[0]);
    memcpy(account.secret,keys[0],account.secret_length);
    const char *hotp[]={"755224","287082","359152","969429","338314","254676","287922","162583","399871","520489"};
    for (uint64_t i=0;i<10;i++) {
        assert(totp_counter_code(&account,i,code)==TOTP_OK);
        assert(strcmp(code,hotp[i])==0);
    }
    assert(totp_counter_code(&account,1111111109ULL/30,code)==TOTP_OK);
    assert(strcmp(code,"081804")==0);
    totp_account_clear(&account);
}

static void invalid(const char *uri)
{
    totp_account_t account;
    memset(&account,0xff,sizeof(account));
    assert(totp_parse_uri((totp_text_t){uri,strlen(uri)},&account)!=TOTP_OK);
    const unsigned char *bytes=(const unsigned char *)&account;
    for (size_t i=0;i<sizeof(account);i++) assert(bytes[i]==0);
}

static void test_parser(void)
{
    totp_account_t account, manual;
    assert(totp_parse_uri(TEXT("otpauth://totp/Example%3Aalice%40example.com?secret=MZXW6&issuer=Example"), &account)==TOTP_OK);
    assert(!strcmp(account.issuer,"Example") && !strcmp(account.account,"alice@example.com"));
    assert(account.secret_length==3 && !memcmp(account.secret,"foo",3));
    assert(account.algorithm==TOTP_SHA1 && account.digits==6 && account.period==30);
    assert(totp_parse_manual(TEXT("Example"),TEXT("alice@example.com"),TEXT("mz-xw 6==="),TOTP_SHA1,6,30,&manual)==TOTP_OK);
    assert(totp_same_identity(&account,&manual));
    assert(!memcmp(account.secret,manual.secret,3));
    assert(totp_parse_uri(TEXT("otpauth://totp/caf%C3%A9?secret=MY%3D%3D%3D%3D%3D%3D&algorithm=SHA512&digits=8&period=60"),&account)==TOTP_OK);
    assert(!strcmp(account.account,"caf\xc3\xa9") && account.secret_length==1);
    assert(account.algorithm==TOTP_SHA512 && account.period==60 && account.digits==8);
    const char *bad[]={
        "https://example.com", "otpauth://hotp/a?secret=MY", "otpauth-migration://offline?data=x",
        "otpauth://totp/a", "otpauth://totp/?secret=MY", "otpauth://totp/a?issuer=x",
        "otpauth://totp/a?secret=", "otpauth://totp/a?secret=MZ", "otpauth://totp/a?secret=M",
        "otpauth://totp/a?secret=MY=", "otpauth://totp/a?secret=M-Y", "otpauth://totp/a?secret=MY&secret=MY",
        "otpauth://totp/a?secret=MY&%73ecret=MY", "otpauth://totp/a?secret=MY&digits=7",
        "otpauth://totp/a?secret=MY&period=0", "otpauth://totp/a?secret=MY&period=121",
        "otpauth://totp/a?secret=MY&algorithm=MD5", "otpauth://totp/a?secret=MY&digits=6&digits=6",
        "otpauth://totp/a?secret=MY&issuer=x&issuer=x", "otpauth://totp/a:b?secret=MY&issuer=c",
        "otpauth://totp/a?secret=MY&", "otpauth://totp/a?secret=MY#fragment",
        "otpauth://totp/%00?secret=MY", "otpauth://totp/%C0%AF?secret=MY",
        "otpauth://totp/%ED%A0%80?secret=MY", "otpauth://totp/%E2%82?secret=MY",
        "otpauth://totp/a?secret=MY&issuer=%", "otpauth://totp/a?secret=MY&counter=1"
    };
    for (size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++) invalid(bad[i]);
    char huge[TOTP_URI_MAX+2]; memset(huge,'A',sizeof(huge));
    assert(totp_parse_uri((totp_text_t){huge,sizeof(huge)},&account)==TOTP_TOO_LONG);
    totp_account_clear(&manual);
}

static void test_gate_and_countdown(void)
{
    app_session_t session;
    app_session_init(&session,0);
    app_epoch_t epoch = app_session_epoch(&session);
    totp_account_t account;
    assert(totp_parse_manual(TEXT(""),TEXT("test"),TEXT("JBSWY3DPEHPK3PXP"),TOTP_SHA1,6,60,&account)==TOTP_OK);
    totp_cache_t cache={0};
    totp_display_t display;
    assert(totp_refresh(&session,epoch,&account,1,59,&cache,&display)==TOTP_ACCESS_DENIED);
    session.state=APP_STATE_UNLOCKED;
    session.media=APP_MEDIA_REGISTERED;
    session.authenticated=true;
    session.clock_trusted=true;
    assert(totp_refresh(&session,epoch,&account,1,59,&cache,&display)==TOTP_OK);
    assert(display.seconds_left==1);
    assert(totp_refresh(&session,epoch,&account,1,60,&cache,&display)==TOTP_OK);
    assert(display.seconds_left==60 && cache.counter==1);
    assert(totp_refresh(&session,epoch,&account,1,20000000000LL,&cache,&display)==TOTP_OK);
    session.clock_trusted=false;
    assert(totp_refresh(&session,epoch,&account,1,60,&cache,&display)==TOTP_ACCESS_DENIED);
    assert(!cache.valid && !display.code[0]);
    session.clock_trusted=true;
    session.epoch.card++;
    assert(totp_refresh(&session,epoch,&account,1,60,&cache,&display)==TOTP_ACCESS_DENIED);
    epoch=app_session_epoch(&session);
    assert(totp_refresh(&session,epoch,&account,1,60,&cache,&display)==TOTP_OK);
    session.media=APP_MEDIA_ABSENT;
    assert(totp_refresh(&session,epoch,&account,1,60,&cache,&display)==TOTP_ACCESS_DENIED);
    totp_account_clear(&account);
}

int main(void)
{
    test_vectors();
    totp_diagnostic_result_t diagnostic = totp_diagnostic_run();
    assert(diagnostic.rfc6238_passed == 18 && diagnostic.rfc4226_passed == 10);
    assert(diagnostic.parser_passed == diagnostic.parser_total);
    totp_cache_t cache = {0};
    totp_display_t display;
    assert(totp_diagnostic_live(59, &cache, &display) == TOTP_OK);
    assert(strcmp(display.code, "287082") == 0 && display.seconds_left == 1);
    assert(totp_diagnostic_live(-1, &cache, &display) == TOTP_ACCESS_DENIED);
    assert(!display.code[0] && !cache.valid);
    test_parser();
    test_gate_and_countdown();
    puts("PASS: RFC 6238 and RFC 4226 vectors, canonical provisioning, access gates and countdown");
    return 0;
}
