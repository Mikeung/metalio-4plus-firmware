// host_test_ime.c — Kiem chung engine go tieng Viet (main/vi_ime.c)
// tren host: nap chuoi phim tho ASCII qua vi_editor_feed (dung duong
// di cua ban phim cham), so sanh van ban UTF-8 cuoi cung. Gom Telex,
// VNI, EN, hoan nguyen ky tu khong hop le, chuoi tron Anh-Viet,
// backspace theo tung phim tho, va xoa UTF-8 o phan da chot.
#include <stdio.h>
#include <string.h>

#include "../main/vi_ime.h"

static int s_fail;
static int s_total;

static void type_str(vi_editor_t *ed, const char *keys) {
    for (const char *p = keys; *p; p++) {
        vi_editor_feed(ed, *p);
    }
}

static void check(vi_lang_t lang, const char *keys, const char *want) {
    vi_editor_t ed;
    vi_editor_init(&ed, lang);
    type_str(&ed, keys);
    s_total++;
    if (strcmp(vi_editor_text(&ed), want) != 0) {
        printf("FAIL [%d] keys=\"%s\" -> \"%s\", want \"%s\"\n",
               (int)lang, keys, vi_editor_text(&ed), want);
        s_fail++;
    }
}

#define TX(keys, want) check(VI_LANG_TELEX, keys, want)
#define VN(keys, want) check(VI_LANG_VNI, keys, want)
#define EN(keys, want) check(VI_LANG_EN, keys, want)

static void check_true(const char *name, int cond) {
    s_total++;
    if (!cond) {
        printf("FAIL %s\n", name);
        s_fail++;
    }
}

int main(void) {
    /* ---- Telex: ghep dau co ban ---- */
    TX("vieetj", "việt");
    TX("tieengs", "tiếng");
    TX("dduowngf", "đường");
    TX("nguowif", "người");
    TX("khoer", "khỏe");
    TX("quynhf", "quỳnh");
    TX("gox", "gõ");
    TX("xoas", "xoá");
    TX("hoanf", "hoàn");
    TX("hoaf", "hoà");       /* cap "oa" mo: dau tren a (như "xoá") */
    TX("toois", "tối");
    TX("muas", "múa");
    TX("mias", "mía");
    TX("tuys", "túy");       /* quy tac hien hanh: dau tren u */
    TX("cuooif", "cuồi");
    TX("nguyeenx", "nguyễn");
    TX("chaof", "chào");
    TX("chaos", "cháo");
    TX("ddi", "đi");
    TX("dd", "đ");
    TX("w", "ư");
    TX("ws", "ứ");           /* w = u+ rieng, s = sac: Telex hop le */
    TX("uw", "ư");
    TX("uow", "ươ");
    TX("awn", "ăn");
    TX("towis", "tới");
    TX("luw", "lư");
    TX("sachs", "sách");
    TX("hocj", "học");
    TX("as", "á");
    TX("asa", "ấ");          /* sua dau khi go them nguyen am sau */
    TX("asf", "à");          /* go dau khac = thay dau */
    TX("asz", "a");          /* z go dau thanh */
    TX("es", "é");
    TX("if", "ì");
    TX("gias", "giá");       /* gi + nguyen am: i la phu am truot */
    TX("quas", "quá");       /* qu: u la phu am truot */
    TX("quys", "quý");
    TX("thoaif", "thoài");   /* 3 nguyen am, am mo: dau o giua */
    TX("ngoaif", "ngoài");
    TX("ddoongf", "đồng");
    TX("xuaans", "xuấn");
    TX("kieeur", "kiểu");
    TX("chuyeenr", "chuyển");
    TX("doanf", "doàn");     /* d don khong thanh đ */
    TX("ddoanf", "đoàn");
    TX("thuw", "thư");
    TX("duong", "duong");    /* khong go dau -> nguyen van */
    TX("nghieeng", "nghiêng");

    /* ---- Telex: hoa/thuong + hoan nguyen + bien tu ---- */
    TX("Vieetj", "Việt");
    TX("DDI", "ĐI");
    TX("AS", "Á");
    TX("sf", "sf");          /* chua co nguyen am: giu nguyen */
    TX("rj", "rj");
    TX("zz", "zz");
    TX("uww", "ưw");         /* w thu hai khong ap duoc: chu w */
    TX("Xin chaof", "Xin chào");
    TX("Tooi laf nguowif Vieetj", "Tôi là người Việt");
    TX("chaof!", "chào!");
    TX("vieetj.", "việt.");
    TX("lop12", "lop12");    /* chu so la bien tu o Telex */

    /* ---- VNI ---- */
    VN("vie65t", "việt");
    VN("tie61ng", "tiếng");
    VN("d9u7o7ng2", "đường");
    VN("nguoi72", "người");
    VN("kho3e", "khỏe");
    VN("a1", "á");
    VN("a2", "à");
    VN("a5", "ạ");
    VN("a10", "a");          /* 0 go dau thanh */
    VN("a6", "â");
    VN("a8", "ă");
    VN("o7", "ơ");
    VN("u7", "ư");
    VN("e6", "ê");
    VN("o6", "ô");
    VN("d9", "đ");
    VN("sach1", "sách");
    VN("hoc5", "học");
    VN("123", "123");        /* so khong ap duoc -> chu so thuong */
    VN("xoa1", "xoá");
    VN("a60", "a");          /* 0 go ca dau phu khi khong co dau thanh */

    /* ---- EN ---- */
    EN("Hello", "Hello");
    EN("abc123", "abc123");
    EN("Xin chao", "Xin chao");

    /* ---- Backspace theo tung phim tho (Telex) ---- */
    {
        vi_editor_t ed;
        vi_editor_init(&ed, VI_LANG_TELEX);
        type_str(&ed, "vieetj");
        check_true("bs0 viet", strcmp(vi_editor_text(&ed), "việt") == 0);
        vi_editor_backspace(&ed);
        check_true("bs1 viet", strcmp(vi_editor_text(&ed), "viêt") == 0);
        vi_editor_backspace(&ed);
        check_true("bs2 viet", strcmp(vi_editor_text(&ed), "viê") == 0);
        vi_editor_backspace(&ed);
        check_true("bs3 viet", strcmp(vi_editor_text(&ed), "vie") == 0);
        vi_editor_backspace(&ed);
        check_true("bs4 viet", strcmp(vi_editor_text(&ed), "vi") == 0);
        vi_editor_feed(&ed, 's');
        check_true("bs+s -> vi sac", strcmp(vi_editor_text(&ed), "ví") == 0);
        check_true("char_count vi sac",
                   vi_editor_char_count(&ed) == 2);
    }
    /* ---- Backspace xuyen bien tu (phan da chot, UTF-8) ---- */
    {
        vi_editor_t ed;
        vi_editor_init(&ed, VI_LANG_TELEX);
        type_str(&ed, "ab cd");
        for (int i = 0; i < 5; i++) vi_editor_backspace(&ed);
        check_true("bs xuyen tu -> rong",
                   strcmp(vi_editor_text(&ed), "") == 0);
    }
    {
        vi_editor_t ed;
        vi_editor_init(&ed, VI_LANG_EN);
        vi_editor_set_text(&ed, "Việt");
        vi_editor_backspace(&ed);
        check_true("bs set_text 1", strcmp(vi_editor_text(&ed), "Việ") == 0);
        vi_editor_backspace(&ed);
        check_true("bs set_text 2 (xoa nguyen 1 ky tu ghep)",
                   strcmp(vi_editor_text(&ed), "Vi") == 0);
    }
    /* ---- Chuyen ngon ngu giua chung ---- */
    {
        vi_editor_t ed;
        vi_editor_init(&ed, VI_LANG_TELEX);
        type_str(&ed, "chaof");
        vi_editor_set_lang(&ed, VI_LANG_EN);
        type_str(&ed, " ban");
        check_true("telex->en", strcmp(vi_editor_text(&ed), "chào ban") == 0);
    }
    /* ---- Xoa het ---- */
    {
        vi_editor_t ed;
        vi_editor_init(&ed, VI_LANG_TELEX);
        type_str(&ed, "vieetj");
        vi_editor_clear(&ed);
        check_true("clear", strcmp(vi_editor_text(&ed), "") == 0);
        type_str(&ed, "as");
        check_true("clear roi go lai", strcmp(vi_editor_text(&ed), "á") == 0);
    }

    printf("IME host test: %d/%d dat\n", s_total - s_fail, s_total);
    return s_fail ? 1 : 0;
}
