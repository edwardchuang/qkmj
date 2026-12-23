#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mjdef.h"
#include "qkmj.h"

#define THREE_CARD 1
#define STRAIGHT_CARD 2
#define PAIR_CARD 3

/*******************  拆牌樹與內部狀態定義  **********************/

typedef struct nodetype {
  char info[5];
  int end;
  int type;
  struct nodetype* three;    /* 刻子 */
  struct nodetype* straight; /* 順子 */
  struct nodetype* pair;     /* 對子 */
  struct nodetype* father;
} * NODEPTR;

struct card_info_type {
  int info;
  int flag; /* 0 表示已選用，1 表示尚未選用 */
};

struct component_type {
  int type;
  /* 0:無效  1:該花色無牌  2:全為面子  3:含一組對子  4:含兩組以上對子 */
  char info[10][5];
};

static struct card_info_type card_info[20];
static struct component_type card_component[6][50];
static char pool_buf[20];
static int comb_count[6];
static int count2;
static int suit;

/* 拆牌樹前置宣告 */
static NODEPTR make_three(NODEPTR node);
static NODEPTR make_straight(NODEPTR node);
static NODEPTR make_pair(NODEPTR node);

/* 各項台數檢查函式前置宣告 */
static void check_tai0(int sit, int comb);
static void check_tai1(int sit, int comb);
static void check_tai2(int sit, int comb);
static void check_tai3(int sit, int comb);
static void check_tai4(int sit, int comb);
static void check_tai5(int sit, int comb);
static void check_tai6(int sit, int comb);
static void check_tai7(int sit, int comb);
static void check_tai9(int sit, int comb);
static void check_tai10(int sit, int comb);
static void check_tai11(int sit, int comb);
static void check_tai12(int sit, int comb);
static void check_tai13(int sit, int comb);
static void check_tai14(int sit, int comb);
static void check_tai15(int sit, int comb);
static void check_tai16(int sit, int comb);
static void check_tai21(int sit, int comb);
static void check_tai22(int sit, int comb);
static void check_tai23(int sit, int comb);
static void check_tai24(int sit, int comb, int make_card);
static void check_tai25(int sit, int comb);
static void check_tai26(int sit, int comb);
static void check_tai27(int sit, int comb);
static void check_tai31(int sit, int comb);
static void check_tai32(int sit, int comb);
static void check_tai33(int sit, int comb);
static void check_tai34(int sit, int comb);
static void check_tai35(int sit, int comb);
static void check_tai36(int sit, int comb);
static void check_tai37(int sit, int comb);
static void check_tai39(int sit, int comb);
static void check_tai40(int sit, int comb);
static void check_tai41(int sit, int comb);
static void check_tai42(int sit, int comb);
static void check_tai43(int sit, int comb);
static void check_tai45(int sit, int comb, int make_card);
static void check_tai46(int sit, int comb);
static void check_tai47(int sit, int comb);
static void check_tai49(int sit, int comb);
static void check_tai50(int sit, int comb);
static void check_tai51(int sit, int comb);
static void check_tai52(int sit, int comb);

/*******************  牌型判斷輔助函式  **********************/

/* 判斷是否為數牌么九（1 或 9） */
static bool is_terminal_card(int card) {
  return card > 0 && card < 30 && (card % 10 == 1 || card % 10 == 9);
}

/* 判斷是否為字牌（風牌 31~34 或三元牌 41~43） */
static bool is_honor_card(int card) {
  return (card >= 31 && card <= 34) || (card >= 41 && card <= 43);
}

/* 判斷一組牌（索引 1~3）是否包含么九數牌 */
static bool set_has_terminal(const char* set_cards) {
  return (set_cards[1] % 10 == 1 || set_cards[1] % 10 == 9 ||
          set_cards[2] % 10 == 1 || set_cards[2] % 10 == 9 ||
          set_cards[3] % 10 == 1 || set_cards[3] % 10 == 9);
}

/* 判斷一組牌是否為字牌，或包含么九數牌 */
static bool is_terminal_or_honor_set(const char* set_cards) {
  if (set_cards[1] >= 30) {
    return true;
  }
  return set_has_terminal(set_cards);
}

/* 判斷三張副露牌（索引 1~3）是否全為么九（1 或 9） */
static bool is_out_meld_all_terminals(const char* out_meld) {
  for (int k = 1; k <= 3; k++) {
    int rank = out_meld[k] % 10;
    if (rank != 1 && rank != 9) {
      return false;
    }
  }
  return true;
}

/* 尋找手牌與副露中第一張數牌的花色（0=萬、1=索、2=筒）；全為字牌時回傳 -1 */
static int find_first_suit_kind(int sit) {
  for (int i = 0; i <= pool[sit].num; i++) {
    int kind = pool_buf[i] / 10;
    if (kind <= 2) {
      return kind;
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    int kind = pool[sit].out_card[i][1] / 10;
    if (kind <= 2) {
      return kind;
    }
  }
  return -1;
}

/*******************  拆牌樹建構與走訪  **********************/

static NODEPTR getnode(void) {
  NODEPTR p = (NODEPTR)malloc(sizeof(struct nodetype));
  if (p == NULL) {
    fprintf(stderr, "Out of memory\n");
    exit(1);
  }
  return p;
}

static NODEPTR maketree(NODEPTR node) {
  NODEPTR p = getnode();
  p->info[0] = 0;
  p->type = 0;
  p->end = 0;
  p->three = NULL;
  p->straight = NULL;
  p->pair = NULL;
  p->father = node;
  return p;
}

static void build_tree(NODEPTR node) {
  node->three = make_three(node); /* 會一併檢查是否已無剩餘手牌 */
  if (!node->end) {
    node->straight = make_straight(node);
  } else {
    node->straight = NULL;
  }
  if (!node->end && node->three == NULL) {
    /* 若無法湊成刻子，才嘗試拆出對子以避免重複排列 */
    node->pair = make_pair(node);
  } else {
    node->pair = NULL;
  }
}

/* 沿著父節點回溯，將此路徑上已選用的牌標記為 flag = 0 */
static void mark_card(NODEPTR node) {
  if (node->father == NULL) {
    return;
  }
  int i = 0;
  for (int j = 0; card_info[j].info; j++) {
    if (node->info[i] == card_info[j].info && card_info[j].flag) {
      i++;
      card_info[j].flag = 0;
      if (!node->info[i]) {
        break;
      }
    }
  }
  mark_card(node->father);
}

/* 找出目前尚未選用的第一張牌 */
static int find_lead(void) {
  for (int i = 0; card_info[i].info; i++) {
    if (card_info[i].flag) {
      return card_info[i].info;
    }
  }
  return 0;
}

/* 重設旗標並標記既有路徑後，取得下一張起始牌；無牌可選時標記 node->end */
static int prepare_lead_card(NODEPTR node) {
  for (int i = 0; card_info[i].info; i++) {
    card_info[i].flag = 1;
  }
  mark_card(node);
  int lead = find_lead();
  if (lead == 0) {
    node->end = 1;
  }
  return lead;
}

static NODEPTR make_three(NODEPTR node) {
  int lead = prepare_lead_card(node);
  if (lead == 0) {
    return NULL;
  }
  NODEPTR p = maketree(node);

  /* 收集三張相同牌組成刻子 */
  int j = 0;
  for (int i = 0; card_info[i].info && j < 3; i++) {
    if (card_info[i].flag && card_info[i].info == lead) {
      p->info[j++] = (char)lead;
      card_info[i].flag = 0;
    }
  }
  if (j < 3) {
    free(p);
    return NULL;
  }
  p->info[j] = 0;
  p->type = THREE_CARD;
  build_tree(p);
  return p;
}

static NODEPTR make_straight(NODEPTR node) {
  int lead = prepare_lead_card(node);
  if (lead == 0 || lead >= 31) {
    /* 無剩餘牌或字牌（>= 31）無法組成順子 */
    return NULL;
  }
  NODEPTR p = maketree(node);

  /* 收集三張連續數牌組成順子 */
  int j = 0;
  for (int i = 0; card_info[i].info && j < 3; i++) {
    if (card_info[i].flag && card_info[i].info == lead) {
      p->info[j++] = (char)lead;
      card_info[i].flag = 0;
      lead++;
    }
  }
  if (j < 3 || lead >= 31) {
    free(p);
    return NULL;
  }
  p->info[j] = 0;
  p->type = STRAIGHT_CARD;
  build_tree(p);
  return p;
}

static NODEPTR make_pair(NODEPTR node) {
  int lead = prepare_lead_card(node);
  if (lead == 0) {
    return NULL;
  }
  NODEPTR p = maketree(node);

  /* 收集兩張相同牌組成對子 */
  int j = 0;
  for (int i = 0; card_info[i].info && j < 2; i++) {
    if (card_info[i].flag && card_info[i].info == lead) {
      p->info[j++] = (char)lead;
      card_info[i].flag = 0;
    }
  }
  if (j < 2) {
    free(p);
    return NULL;
  }
  p->info[j] = 0;
  p->type = PAIR_CARD;
  build_tree(p);
  return p;
}

/* 記錄有效拆牌路徑至陣列（附帶陣列邊界保護） */
static void list_path(NODEPTR p) {
  if (comb_count[suit] >= 50 || count2 >= 10) {
    return;
  }
  int i = 0;
  while (i < 4 && p->info[i]) {
    card_component[suit][comb_count[suit]].info[count2][i] = p->info[i];
    i++;
  }
  if (p->type == PAIR_CARD) {
    if (card_component[suit][comb_count[suit]].type >= 3) {
      card_component[suit][comb_count[suit]].type = 4;
    } else {
      card_component[suit][comb_count[suit]].type = 3;
    }
  }
  card_component[suit][comb_count[suit]].info[count2][i] = 0;
  count2++;
  if (p->father->father) {
    list_path(p->father);
  }
}

static void pretrav(NODEPTR p) {
  if (p == NULL) {
    return;
  }
  if (p->end) {
    /* 防止組合數超過 card_component[6][50] 上限 */
    if (comb_count[suit] >= 50) {
      return;
    }
    count2 = 0;
    if (p->father != NULL) {
      card_component[suit][comb_count[suit]].type = 2;
      list_path(p);
    } else {
      card_component[suit][0].type = 1;
    }
    comb_count[suit]++;
  }
  if (comb_count[suit] < 50) {
    pretrav(p->three);
  }
  if (comb_count[suit] < 50) {
    pretrav(p->straight);
  }
  if (comb_count[suit] < 50) {
    pretrav(p->pair);
  }
}

static void free_tree(NODEPTR p) {
  if (p == NULL) {
    return;
  }
  if (p->three) {
    free_tree(p->three);
  }
  if (p->straight) {
    free_tree(p->straight);
  }
  if (p->pair) {
    free_tree(p->pair);
  }
  free(p);
}

/*
 * 檢查是否胡牌 (Check Make)
 * 嘗試將手牌與胡牌張組合成五組面子與一組雀頭。
 * method == 0 僅判定能否胡牌；method != 0 進一步列舉組合並計算台數。
 */
int check_make(int sit, int card, int method) {
  NODEPTR p[6]; /* p[0]=萬 p[1]=索 p[2]=筒 p[3]=風牌 p[4]=三元牌 */
  int i;

  /* 複製手牌並加入胡牌張至緩衝區 */
  for (i = 0; i < pool[sit].num; i++) {
    pool_buf[i] = pool[sit].card[i];
  }
  pool_buf[i] = (char)card;
  pool_buf[i + 1] = 0;

  /* 將緩衝區依牌面數值由小到大排序 */
  for (i = 0; i <= pool[sit].num; i++) {
    for (int j = 0; j < pool[sit].num - i; j++) {
      if (pool_buf[j] > pool_buf[j + 1]) {
        char tmp = pool_buf[j];
        pool_buf[j] = pool_buf[j + 1];
        pool_buf[j + 1] = tmp;
      }
    }
  }

  for (i = 0; i < 5; i++) {
    for (int j = 0; j < 50; j++) {
      card_component[i][j].type = 0;
      for (int k = 0; k < 10; k++) {
        card_component[i][j].info[k][0] = 0;
      }
    }
    comb_count[i] = 0;
  }

  /* 依五類花色各自建立拆牌樹並回收記憶體 */
  int j = 0;
  for (suit = 0; suit < 5; suit++) {
    int k = 0;
    while (k < 20 && pool_buf[j] < suit * 10 + 10 && pool_buf[j] > suit * 10) {
      card_info[k].info = pool_buf[j];
      card_info[k].flag = 1;
      j++;
      k++;
    }
    if (k < 20) {
      card_info[k].info = 0;
    }

    p[suit] = maketree(NULL);
    card_component[suit][0].type = 0;
    build_tree(p[suit]);
    pretrav(p[suit]);
    free_tree(p[suit]);
  }

  int pair = 0;
  int make = 1;
  for (i = 0; i < 5; i++) {
    int suit_type = card_component[i][0].type;
    if (suit_type == 0 || suit_type == 4) {
      /* 該花色無合法拆法，或同一花色出現兩組以上對子 */
      make = 0;
      break;
    }
    if (suit_type == 3) {
      pair++;
    }
  }

  if (pair != 1) {
    make = 0;
  }
  if (make && method) {
    full_check(sit, card);
  }
  return make;
}

int valid_type(int type) {
  return (type == 1 || type == 2 || type == 3) ? 1 : 0;
}

/* 枚舉所有合法拆牌組合並計算最高台數（受限於 card_comb[20] 上限） */
void full_check(int sit, int make_card) {
  int suit_count[6];
  int count = 0;

  for (int i = 0; i < 20; i++) {
    card_comb[i].set_count = 0;
  }
  for (int i = 0; i < 6; i++) {
    suit_count[i] = 0;
  }

  /* 走訪萬／索／筒三門有效組合，並以 count < 20 防止 card_comb 陣列溢位 */
  for (suit_count[0] = 0; suit_count[0] < comb_count[0] && count < 20;
       suit_count[0]++) {
    if (!valid_type(card_component[0][suit_count[0]].type)) {
      continue;
    }
    for (suit_count[1] = 0; suit_count[1] < comb_count[1] && count < 20;
         suit_count[1]++) {
      if (!valid_type(card_component[1][suit_count[1]].type)) {
        continue;
      }
      for (suit_count[2] = 0; suit_count[2] < comb_count[2] && count < 20;
           suit_count[2]++) {
        if (!valid_type(card_component[2][suit_count[2]].type)) {
          continue;
        }
        int set2 = 0;
        for (int i = 0; i < 5; i++) {
          int set1 = 0;
          while (set1 < 10 && set2 < 9 &&
                 card_component[i][suit_count[i]].info[set1][0]) {
            int card = 0;
            while (card < 4 &&
                   card_component[i][suit_count[i]].info[set1][card]) {
              card_comb[count].info[set2][card + 1] =
                  card_component[i][suit_count[i]].info[set1][card];
              card++;
            }
            if (card_comb[count].info[set2][1] ==
                card_comb[count].info[set2][2]) {
              card_comb[count].info[set2][0] = 2; /* 刻子 */
            } else {
              card_comb[count].info[set2][0] = 1; /* 順子 */
            }
            if (card == 2) {
              card_comb[count].info[set2][0] = 10; /* 雀頭 */
            }
            card_comb[count].info[set2][card + 1] = 0;
            set1++;
            set2++;
          }
          card_comb[count].info[set2][0] = 0;
          card_comb[count].set_count = set2;
        }
        count++;
      }
    }
  }

  for (int i = 0; i < count; i++) {
    check_tai(sit, i, make_card);
    card_comb[i].tai_sum = 0;
    for (int j = 0; j <= 52; j++) {
      card_comb[i].tai_sum += card_comb[i].tai_score[j];
    }
  }
  comb_num = count;
}

/* 統計手牌與副露中指定牌面的總張數 */
static int exist_card(int sit, int card) {
  int exist = 0;

  for (int i = 0; i <= pool[sit].num; i++) {
    if (pool_buf[i] == card) {
      exist++;
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    int j = 1;
    while (pool[sit].out_card[i][j]) {
      if (pool[sit].out_card[i][j] == card) {
        exist++;
      }
      j++;
    }
  }
  return exist;
}

/* 統計手牌拆解與副露中指定牌面的刻子／槓子組數 */
static int exist_3(int sit, int card, int comb) {
  int exist = 0;
  int set = 0;

  while (card_comb[comb].info[set][0]) {
    if (card_comb[comb].info[set][0] == 2 &&
        card_comb[comb].info[set][1] == card) {
      exist++;
    }
    set++;
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][1] == card && pool[sit].out_card[i][2] == card &&
        pool[sit].out_card[i][3] == card) {
      exist++;
    }
  }
  return exist;
}

/* 統計手牌拆解與副露中以指定牌面為起始的順子組數 */
static int exist_straight(int sit, int card, int comb) {
  int exist = 0;
  int set = 0;

  while (card_comb[comb].info[set][0]) {
    if (card_comb[comb].info[set][0] == 1 &&
        card_comb[comb].info[set][1] == card) {
      exist++;
    }
    set++;
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][0] == 7 && pool[sit].out_card[i][2] == card) {
      exist++;
    }
    if (pool[sit].out_card[i][0] == 8 && pool[sit].out_card[i][1] == card) {
      exist++;
    }
    if (pool[sit].out_card[i][0] == 9 && pool[sit].out_card[i][1] == card) {
      exist++;
    }
  }
  return exist;
}

/*******************  台數規則檢查  **********************/

void check_tai(int sit, int comb, int make_card) {
  for (int i = 0; i < 100; i++) {
    card_comb[comb].tai_score[i] = 0;
  }
  check_tai0(sit, comb);
  check_tai1(sit, comb);
  check_tai2(sit, comb);
  check_tai3(sit, comb);
  check_tai4(sit, comb);
  check_tai5(sit, comb);
  check_tai6(sit, comb);
  check_tai7(sit, comb);
  check_tai9(sit, comb);
  check_tai10(sit, comb);
  check_tai11(sit, comb);
  check_tai12(sit, comb);
  check_tai13(sit, comb);
  check_tai14(sit, comb);
  check_tai15(sit, comb);
  check_tai16(sit, comb);
  check_tai21(sit, comb);
  check_tai22(sit, comb);
  check_tai23(sit, comb);
  check_tai24(sit, comb, make_card);
  check_tai25(sit, comb);
  check_tai26(sit, comb);
  check_tai27(sit, comb);
  check_tai31(sit, comb);
  check_tai32(sit, comb);
  check_tai33(sit, comb);
  check_tai34(sit, comb);
  check_tai35(sit, comb);
  check_tai36(sit, comb);
  check_tai37(sit, comb);
  check_tai39(sit, comb);
  check_tai40(sit, comb);
  check_tai41(sit, comb);
  check_tai42(sit, comb);
  check_tai43(sit, comb);
  check_tai45(sit, comb, make_card);
  check_tai46(sit, comb);
  check_tai47(sit, comb);
  check_tai49(sit, comb);
  check_tai50(sit, comb);
  check_tai51(sit, comb);
  check_tai52(sit, comb);
}

/* 莊家 */
static void check_tai0(int sit, int comb) {
  if (info.dealer == sit) {
    card_comb[comb].tai_score[0] = tai[0].score;
  }
}

/* 門清 */
static void check_tai1(int sit, int comb) {
  if (pool[sit].num == 16) {
    card_comb[comb].tai_score[1] = tai[1].score;
  }
}

/* 自摸 */
static void check_tai2(int sit, int comb) {
  if (sit == card_owner) {
    card_comb[comb].tai_score[2] = tai[2].score;
  }
}

/* 斷么九 */
static void check_tai3(int sit, int comb) {
  if (!exist_card(sit, 1) && !exist_card(sit, 9) && !exist_card(sit, 11) &&
      !exist_card(sit, 19) && !exist_card(sit, 21) && !exist_card(sit, 29) &&
      !exist_card(sit, 31) && !exist_card(sit, 32) && !exist_card(sit, 33) &&
      !exist_card(sit, 34) && !exist_card(sit, 41) && !exist_card(sit, 42) &&
      !exist_card(sit, 43)) {
    card_comb[comb].tai_score[3] = tai[3].score;
  }
}

/* 一杯口／二杯口（雙龍抱） */
static void check_tai4(int sit, int comb) {
  int straight[30];
  int double_straight_num = 0;

  if (pool[sit].num != 16) {
    /* 必須門清 */
    return;
  }
  for (int i = 0; i < 30; i++) {
    straight[i] = 0;
  }
  for (int i = 0; i < card_comb[comb].set_count; i++) {
    if (card_comb[comb].info[i][0] == 1) {
      int idx = (unsigned char)card_comb[comb].info[i][1];
      if (idx < 30) {
        straight[idx]++;
      }
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][0] == 7) {
      int idx = (unsigned char)pool[sit].out_card[i][2];
      if (idx < 30) {
        straight[idx]++;
      }
    }
    if (pool[sit].out_card[i][0] == 8 || pool[sit].out_card[i][0] == 9) {
      int idx = (unsigned char)pool[sit].out_card[i][1];
      if (idx < 30) {
        straight[idx]++;
      }
    }
  }
  for (int i = 0; i < 30; i++) {
    if (straight[i] >= 2) {
      double_straight_num++;
    }
  }
  if (double_straight_num == 1) {
    card_comb[comb].tai_score[4] = tai[4].score;
  }
  if (double_straight_num >= 2) {
    card_comb[comb].tai_score[28] = tai[28].score;
  }
}

/* 槓上開花 */
static void check_tai5(int sit, int comb) {
  (void)sit;
  if (in_kang) {
    card_comb[comb].tai_score[5] = tai[5].score;
  }
}

/* 海底摸月 */
static void check_tai6(int sit, int comb) {
  if ((144 - card_point) == 16 && sit == card_owner) {
    card_comb[comb].tai_score[6] = tai[6].score;
  }
}

/* 河底撈魚 */
static void check_tai7(int sit, int comb) {
  if ((144 - card_point) == 16 && sit != card_owner) {
    card_comb[comb].tai_score[7] = tai[7].score;
  }
}

/* 共用風牌台數計算（圈風／門風與雙風） */
static void check_wind_tai(int sit, int comb, int wind_num, int wind_card,
                           int single_idx, int double_idx) {
  if (exist_card(sit, wind_card) >= 3) {
    if (info.wind == wind_num) {
      card_comb[comb].tai_score[single_idx] += tai[single_idx].score;
    }
    if (pool[sit].door_wind == wind_num) {
      card_comb[comb].tai_score[single_idx] += tai[single_idx].score;
    }
  }
  if (card_comb[comb].tai_score[single_idx] == tai[single_idx].score * 2) {
    card_comb[comb].tai_score[double_idx] = tai[double_idx].score;
    card_comb[comb].tai_score[single_idx] = 0;
  }
}

/* 東風／東風東 */
static void check_tai9(int sit, int comb) {
  check_wind_tai(sit, comb, 1, 31, 9, 17);
}

/* 南風／南風南 */
static void check_tai10(int sit, int comb) {
  check_wind_tai(sit, comb, 2, 32, 10, 18);
}

/* 西風／西風西 */
static void check_tai11(int sit, int comb) {
  check_wind_tai(sit, comb, 3, 33, 11, 19);
}

/* 北風／北風北 */
static void check_tai12(int sit, int comb) {
  check_wind_tai(sit, comb, 4, 34, 12, 20);
}

/* 紅中 */
static void check_tai13(int sit, int comb) {
  if (exist_card(sit, 41) >= 3) {
    card_comb[comb].tai_score[13] = tai[13].score;
  }
}

/* 白板 */
static void check_tai14(int sit, int comb) {
  if (exist_card(sit, 42) >= 3) {
    card_comb[comb].tai_score[14] = tai[14].score;
  }
}

/* 青發 */
static void check_tai15(int sit, int comb) {
  if (exist_card(sit, 43) >= 3) {
    card_comb[comb].tai_score[15] = tai[15].score;
  }
}

/* 花牌 */
static void check_tai16(int sit, int comb) {
  if (pool[sit].door_wind < 1 || pool[sit].door_wind > 4) {
    return;
  }
  if (pool[sit].flower[pool[sit].door_wind - 1]) {
    card_comb[comb].tai_score[16] += tai[16].score;
  }
  if (pool[sit].flower[pool[sit].door_wind + 3]) {
    card_comb[comb].tai_score[16] += tai[16].score;
  }
}

/* 春夏秋冬 */
static void check_tai21(int sit, int comb) {
  if (pool[sit].flower[0] && pool[sit].flower[1] && pool[sit].flower[2] &&
      pool[sit].flower[3]) {
    card_comb[comb].tai_score[21] = tai[21].score;
    card_comb[comb].tai_score[16] -= tai[16].score;
  }
}

/* 梅蘭菊竹 */
static void check_tai22(int sit, int comb) {
  if (pool[sit].flower[4] && pool[sit].flower[5] && pool[sit].flower[6] &&
      pool[sit].flower[7]) {
    card_comb[comb].tai_score[22] = tai[22].score;
    card_comb[comb].tai_score[16] -= tai[16].score;
  }
}

/* 全求人 */
static void check_tai23(int sit, int comb) {
  if (pool[sit].num == 1 && sit != card_owner) {
    card_comb[comb].tai_score[23] = tai[23].score;
  }
}

/* 平胡 */
static void check_tai24(int sit, int comb, int make_card) {
  /* 不可有花牌 */
  for (int i = 0; i < 8; i++) {
    if (pool[sit].flower[i]) {
      return;
    }
  }
  /* 須全為順子，且不可單吊雀頭或字牌當雀頭 */
  for (int i = 0; i < card_comb[comb].set_count; i++) {
    if (card_comb[comb].info[i][0] == 2) {
      return;
    }
    if (card_comb[comb].info[i][0] == 10) {
      if (card_comb[comb].info[i][1] == make_card ||
          card_comb[comb].info[i][1] > 30) {
        return;
      }
    }
  }
  /* 自摸不計平胡 */
  if (turn == card_owner) {
    return;
  }
  /* 副露不可有碰牌或槓牌 */
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][1] == pool[sit].out_card[i][2]) {
      return;
    }
  }
  /* 驗證是否為兩面聽牌 */
  bool two_sided = false;
  bool probed = false;
  if (make_card % 10 <= 6) {
    probed = true;
    if (check_make(sit, make_card + 3, 0)) {
      two_sided = true;
    }
  }
  if (!two_sided && make_card % 10 >= 4) {
    probed = true;
    if (check_make(sit, make_card - 3, 0)) {
      two_sided = true;
    }
  }
  if (probed) {
    check_make(sit, make_card, 0); /* 還原 pool_buf[] */
  }
  if (two_sided) {
    card_comb[comb].tai_score[24] = tai[24].score;
  }
}

/* 混全帶么 */
static void check_tai25(int sit, int comb) {
  bool has_suit_set = false;

  for (int i = 0; i < card_comb[comb].set_count; i++) {
    if (card_comb[comb].info[i][1] < 30) {
      has_suit_set = true;
      if (!set_has_terminal(card_comb[comb].info[i])) {
        return;
      }
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (!is_terminal_or_honor_set(pool[sit].out_card[i])) {
      return;
    }
  }
  if (has_suit_set) {
    card_comb[comb].tai_score[25] = tai[25].score;
    if (pool[sit].num != 16) {
      card_comb[comb].tai_score[25] -= 1;
    }
  }
}

/* 檢查是否存在萬／索／筒三門同數字順子 */
static bool has_three_colored_straights(int sit, int comb) {
  for (int i = 0; i < card_comb[comb].set_count; i++) {
    if (card_comb[comb].info[i][0] == 1) {
      int num = card_comb[comb].info[i][1] % 10;
      if (exist_straight(sit, num, comb) &&
          exist_straight(sit, num + 10, comb) &&
          exist_straight(sit, num + 20, comb)) {
        return true;
      }
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][0] >= 7 && pool[sit].out_card[i][0] <= 9) {
      int num = (pool[sit].out_card[i][0] == 7)
                    ? (pool[sit].out_card[i][2] % 10)
                    : (pool[sit].out_card[i][1] % 10);
      if (exist_straight(sit, num, comb) &&
          exist_straight(sit, num + 10, comb) &&
          exist_straight(sit, num + 20, comb)) {
        return true;
      }
    }
  }
  return false;
}

/* 三色同順 */
static void check_tai26(int sit, int comb) {
  if (!has_three_colored_straights(sit, comb)) {
    return;
  }
  card_comb[comb].tai_score[26] = tai[26].score;
  if (pool[sit].num != 16) {
    card_comb[comb].tai_score[26] -= 1;
  }
}

/* 一條龍 */
static void check_tai27(int sit, int comb) {
  if (exist_straight(sit, 1, comb) && exist_straight(sit, 4, comb) &&
      exist_straight(sit, 7, comb)) {
    card_comb[comb].tai_score[27] = tai[27].score;
  }
  if (exist_straight(sit, 11, comb) && exist_straight(sit, 14, comb) &&
      exist_straight(sit, 17, comb)) {
    card_comb[comb].tai_score[27] = tai[27].score;
  }
  if (exist_straight(sit, 21, comb) && exist_straight(sit, 24, comb) &&
      exist_straight(sit, 27, comb)) {
    card_comb[comb].tai_score[27] = tai[27].score;
  }
  if (card_comb[comb].tai_score[27] && pool[sit].num != 16) {
    card_comb[comb].tai_score[27] -= 1;
  }
}

/* 三色同刻 */
static void check_tai31(int sit, int comb) {
  for (int i = 0; i < card_comb[comb].set_count; i++) {
    if (card_comb[comb].info[i][0] == 2) {
      int num = card_comb[comb].info[i][1] % 10;
      if (exist_3(sit, num, comb) && exist_3(sit, num + 10, comb) &&
          exist_3(sit, num + 20, comb)) {
        card_comb[comb].tai_score[31] = tai[31].score;
        return;
      }
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][1] == pool[sit].out_card[i][2] &&
        pool[sit].out_card[i][1] == pool[sit].out_card[i][3]) {
      int num = pool[sit].out_card[i][1] % 10;
      if (exist_3(sit, num, comb) && exist_3(sit, num + 10, comb) &&
          exist_3(sit, num + 20, comb)) {
        card_comb[comb].tai_score[31] = tai[31].score;
        return;
      }
    }
  }
}

/* 門清自摸 */
static void check_tai32(int sit, int comb) {
  if (pool[sit].num == 16 && sit == card_owner) {
    card_comb[comb].tai_score[32] = tai[32].score;
    card_comb[comb].tai_score[1] = 0;
    card_comb[comb].tai_score[2] = 0;
  }
}

/* 碰碰胡 */
static void check_tai33(int sit, int comb) {
  for (int i = 0; i < card_comb[comb].set_count; i++) {
    if (card_comb[comb].info[i][0] == 1) {
      return;
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][1] != pool[sit].out_card[i][2]) {
      return;
    }
  }
  card_comb[comb].tai_score[33] = tai[33].score;
}

/* 混一色 */
static void check_tai34(int sit, int comb) {
  int kind = find_first_suit_kind(sit);
  if (kind < 0) {
    return;
  }
  for (int i = 0; i <= pool[sit].num; i++) {
    int card_kind = pool_buf[i] / 10;
    if (card_kind <= 2 && card_kind != kind) {
      return;
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    int card_kind = pool[sit].out_card[i][1] / 10;
    if (card_kind <= 2 && card_kind != kind) {
      return;
    }
  }
  card_comb[comb].tai_score[34] = tai[34].score;
}

/* 純全帶么 */
static void check_tai35(int sit, int comb) {
  for (int i = 0; i < card_comb[comb].set_count; i++) {
    if (card_comb[comb].info[i][1] > 30 ||
        !set_has_terminal(card_comb[comb].info[i])) {
      return;
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][1] > 30 ||
        !set_has_terminal(pool[sit].out_card[i])) {
      return;
    }
  }
  card_comb[comb].tai_score[35] = tai[35].score;
  card_comb[comb].tai_score[25] = 0;
}

/* 混老頭 */
static void check_tai36(int sit, int comb) {
  bool has_terminal = false;

  for (int i = 0; i <= pool[sit].num; i++) {
    if (pool_buf[i] < 30) {
      has_terminal = true;
      if (!is_terminal_card(pool_buf[i])) {
        return;
      }
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    /* 非字牌才檢查是否皆為么九牌 */
    if (pool[sit].out_card[i][1] < 30) {
      has_terminal = true;
      if (!is_out_meld_all_terminals(pool[sit].out_card[i])) {
        return;
      }
    }
  }
  if (has_terminal) {
    card_comb[comb].tai_score[36] = tai[36].score;
    card_comb[comb].tai_score[25] = 0;
    card_comb[comb].tai_score[33] = 0;
  }
}

/* 小三元 */
static void check_tai37(int sit, int comb) {
  if (exist_card(sit, 41) >= 2 && exist_card(sit, 42) >= 2 &&
      exist_card(sit, 43) >= 2) {
    card_comb[comb].tai_score[37] = tai[37].score;
    card_comb[comb].tai_score[13] = 0;
    card_comb[comb].tai_score[14] = 0;
    card_comb[comb].tai_score[15] = 0;
  }
}

/* 三槓子／四槓子 */
static void check_tai39(int sit, int comb) {
  int kang_count = 0;

  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][0] == 3 || pool[sit].out_card[i][0] == 11 ||
        pool[sit].out_card[i][0] == 12) {
      kang_count++;
    }
  }
  if (kang_count == 3) {
    card_comb[comb].tai_score[30] = tai[30].score;
  }
  if (kang_count == 4) {
    card_comb[comb].tai_score[39] = tai[39].score;
  }
}

/* 大三元 */
static void check_tai40(int sit, int comb) {
  if (exist_card(sit, 41) >= 3 && exist_card(sit, 42) >= 3 &&
      exist_card(sit, 43) >= 3) {
    card_comb[comb].tai_score[40] = tai[40].score;
    card_comb[comb].tai_score[13] = 0;
    card_comb[comb].tai_score[14] = 0;
    card_comb[comb].tai_score[15] = 0;
    card_comb[comb].tai_score[37] = 0;
  }
}

/* 小四喜 */
static void check_tai41(int sit, int comb) {
  if (exist_card(sit, 31) >= 2 && exist_card(sit, 32) >= 2 &&
      exist_card(sit, 33) >= 2 && exist_card(sit, 34) >= 2) {
    card_comb[comb].tai_score[41] = tai[41].score;
    card_comb[comb].tai_score[9] = 0;
    card_comb[comb].tai_score[10] = 0;
    card_comb[comb].tai_score[11] = 0;
    card_comb[comb].tai_score[12] = 0;
    card_comb[comb].tai_score[17] = 0;
    card_comb[comb].tai_score[18] = 0;
    card_comb[comb].tai_score[19] = 0;
    card_comb[comb].tai_score[20] = 0;
  }
}

/* 清一色 */
static void check_tai42(int sit, int comb) {
  int kind = pool_buf[0] / 10;
  if (kind >= 3) {
    return;
  }
  for (int i = 1; i <= pool[sit].num; i++) {
    if (kind != pool_buf[i] / 10) {
      return;
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (kind != pool[sit].out_card[i][1] / 10) {
      return;
    }
  }
  card_comb[comb].tai_score[42] = tai[42].score;
  card_comb[comb].tai_score[34] = 0;
}

/* 字一色 */
static void check_tai43(int sit, int comb) {
  for (int i = 0; i <= pool[sit].num; i++) {
    if (!is_honor_card(pool_buf[i])) {
      return;
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    int j = 1;
    while (pool[sit].out_card[i][j]) {
      if (!is_honor_card(pool[sit].out_card[i][j])) {
        return;
      }
      j++;
    }
  }
  card_comb[comb].tai_score[43] = tai[43].score;
  card_comb[comb].tai_score[33] = 0;
}

/* 三暗刻／四暗刻／五暗刻 */
static void check_tai45(int sit, int comb, int make_card) {
  int three_card = 0;

  for (int i = 0; i < card_comb[comb].set_count; i++) {
    if (card_comb[comb].info[i][0] == 2) {
      if (card_comb[comb].info[i][1] != make_card || sit == card_owner) {
        three_card++; /* 自摸可算暗刻 */
      }
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][0] == 11) {
      three_card++;
    }
  }
  if (three_card == 3) {
    card_comb[comb].tai_score[29] = tai[29].score;
  }
  if (three_card == 4) {
    card_comb[comb].tai_score[38] = tai[38].score;
  }
  if (three_card == 5) {
    card_comb[comb].tai_score[45] = tai[45].score;
    card_comb[comb].tai_score[33] = 0;
  }
}

/* 清老頭 */
static void check_tai46(int sit, int comb) {
  for (int i = 0; i <= pool[sit].num; i++) {
    if (!is_terminal_card(pool_buf[i])) {
      return;
    }
  }
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][1] > 30 ||
        !is_out_meld_all_terminals(pool[sit].out_card[i])) {
      return;
    }
  }
  card_comb[comb].tai_score[46] = tai[46].score;
  card_comb[comb].tai_score[33] = 0;
  card_comb[comb].tai_score[35] = 0;
  card_comb[comb].tai_score[36] = 0;
}

/* 大四喜 */
static void check_tai47(int sit, int comb) {
  if (exist_card(sit, 31) >= 3 && exist_card(sit, 32) >= 3 &&
      exist_card(sit, 33) >= 3 && exist_card(sit, 34) >= 3) {
    card_comb[comb].tai_score[47] = tai[47].score;
    card_comb[comb].tai_score[9] = 0;
    card_comb[comb].tai_score[10] = 0;
    card_comb[comb].tai_score[11] = 0;
    card_comb[comb].tai_score[12] = 0;
    card_comb[comb].tai_score[17] = 0;
    card_comb[comb].tai_score[18] = 0;
    card_comb[comb].tai_score[19] = 0;
    card_comb[comb].tai_score[20] = 0;
    card_comb[comb].tai_score[41] = 0;
  }
}

/* 天胡 */
static void check_tai49(int sit, int comb) {
  if (pool[sit].first_round && sit == info.dealer) {
    card_comb[comb].tai_score[49] = tai[49].score;
  }
}

/* 地胡 */
static void check_tai50(int sit, int comb) {
  if (pool[sit].first_round && sit == card_owner && sit != info.dealer) {
    card_comb[comb].tai_score[50] = tai[50].score;
  }
}

/* 人胡 */
static void check_tai51(int sit, int comb) {
  if (pool[sit].first_round && sit != card_owner && sit != info.dealer) {
    card_comb[comb].tai_score[51] = tai[51].score;
  }
}

/* 連莊 */
static void check_tai52(int sit, int comb) {
  if (info.cont_dealer && info.dealer == sit) {
    card_comb[comb].tai_score[52] = tai[52].score * info.cont_dealer;
  }
}
