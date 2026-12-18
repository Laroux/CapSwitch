#define CAPS_VERSION(M) M(2,0,2)
#define CAPS_NUM(a,b,c) a,b,c,0
#define CAPS_TEXT(a,b,c) #a "." #b "." #c
#define CAPS_VERSION_STRING CAPS_VERSION(CAPS_TEXT)
#define CAPS_WIDE2(x) L##x
#define CAPS_WIDE(x) CAPS_WIDE2(x)
#define CAPS_WTEXT(a,b,c) CAPS_WIDE(#a) L"." CAPS_WIDE(#b) L"." CAPS_WIDE(#c)
#define CAPS_VERSION_W CAPS_VERSION(CAPS_WTEXT)
