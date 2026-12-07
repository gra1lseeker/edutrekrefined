#include "../Receiver/BadgeEvents.h"
#include <cassert>

int main() {
  BadgePacket packet{};
  assert(parseBadge("EDU2_T02_12345678_ABCD_1", packet));
  assert(packet.index == 1 && packet.epoch == 0x12345678 && packet.click == 0xabcd && packet.active);
  assert(!parseBadge("EDU2_T03_12345678_ABCD_1", packet));
  assert(!parseBadge("EDU2_T02_12345678_ABCD_", packet));
  assert(!parseBadge("EDU2_T02_12345678_ABCD_2", packet));
  assert(!parseBadge("EDU2_T02_+2345678_ABCD_1", packet));

  using E = BadgeEvents;

  // Оба тега рядом: нажатие на любом фиксирует обмен.
  E pairUp;
  assert(pairUp.observe({0, 1, 0, false}, -60, 1) == E::Enter);
  assert(pairUp.observe({1, 1, 0, false}, -60, 2) == E::Enter);
  assert(pairUp.observe({0, 1, 1, true}, -60, 3) == (E::Click | E::Exchange));
  assert(pairUp.observe({0, 1, 1, true}, -60, 4) == 0);
  assert(pairUp.observe({1, 1, 1, true}, -60, 5) == (E::Click | E::Exchange));

  // Второй тег слышен, но далеко: обмена нет, только клик.
  E farOther;
  farOther.observe({0, 1, 0, false}, -60, 1);
  farOther.observe({1, 1, 0, false}, -95, 2);
  assert(farOther.observe({0, 1, 1, true}, -60, 3) == E::Click);

  // Второй тег вообще не слышен.
  E missingOther;
  missingOther.observe({0, 1, 0, false}, -60, 1);
  assert(missingOther.observe({0, 1, 1, true}, -60, 2) == E::Click);

  // Нажавшая метка уже не рядом (присутствие истекло): обмена нет.
  E staleSelf;
  staleSelf.observe({0, 1, 0, false}, -60, 1);
  staleSelf.observe({1, 1, 0, false}, -60, 2);
  assert(staleSelf.observe({0, 1, 1, true}, -60, 5001) == E::Click);

  // Присутствие другого тега истекло, хотя expire() ещё не вызывали.
  E staleOther;
  staleOther.observe({0, 1, 0, false}, -60, 1);
  staleOther.observe({1, 1, 0, false}, -60, 2);
  assert(staleOther.observe({0, 1, 1, true}, -60, 5003) == E::Click);

  // LEAVE после пропажи сигнала.
  E leaving;
  leaving.observe({0, 1, 0, false}, -60, 1);
  assert(!leaving.expire(0, 4000));
  assert(leaving.expire(0, 4001));

  // Перезагрузка тега (сменился epoch): нажатие не засчитывается.
  E rebooted;
  rebooted.observe({0, 1, 5, false}, -60, 1);
  assert(rebooted.observe({0, 2, 0, true}, -60, 2) == 0);
  assert(rebooted.observe({0, 2, 1, true}, -60, 3) == E::Click);

  // Переполнение счётчика нажатий.
  E wrap;
  wrap.observe({0, 1, 0xffff, false}, -60, 1);
  wrap.observe({1, 1, 0, false}, -60, 1);
  assert(wrap.observe({0, 1, 0, true}, -60, 2) == (E::Click | E::Exchange));

  // Переполнение millis().
  E clockWrap;
  const uint32_t before = 0xffffff00u;
  clockWrap.observe({0, 1, 0, false}, -60, before);
  clockWrap.observe({1, 1, 0, false}, -60, before);
  assert(clockWrap.observe({0, 1, 1, true}, -60, before + 50u) == (E::Click | E::Exchange));
  assert(!clockWrap.expire(0, before + 500u));
  assert(clockWrap.isNear(0, before + 500u));

  // После LEAVE нажатие не даёт обмена.
  E reenter;
  reenter.observe({0, 1, 0, false}, -60, 0);
  reenter.observe({1, 1, 0, false}, -60, 0);
  assert(reenter.expire(0, 4000));
  assert(!reenter.isNear(0, 4000));
  assert(reenter.observe({0, 1, 1, true}, -60, 4010) == (E::Click | E::Enter));
}