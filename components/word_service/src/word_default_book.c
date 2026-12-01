/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file word_default_book.c
 * @brief Compiled-in starter wordbook in standard .jsonl format.
 *
 * Written to <app_dir>/words/cet6.jsonl on first boot when no wordbook is
 * present. Users can replace it or upload any custom .jsonl/.json/.csv book
 * from the Mobile App or Web Console without reflashing.
 */

#include "word_default_book.h"

const char WORD_DEFAULT_BOOK_JSONL[] =
    "{\"_meta\":true,\"title\":\"六级核心词汇（内置示例）\",\"lang\":\"en\",\"version\":2}\n"
    "{\"id\":1,\"spelling\":\"abandon\",\"phonetic\":\"/əˈbændən/\",\"meaning\":\"v. 放弃；抛弃；遗弃\",\"example\":\"He abandoned his car in the snow.\",\"example_cn\":\"他在雪地里弃车而去。\"}\n"
    "{\"id\":2,\"spelling\":\"ability\",\"phonetic\":\"/əˈbɪləti/\",\"meaning\":\"n. 能力；才能\",\"example\":\"She has the ability to solve hard problems.\",\"example_cn\":\"她有解决难题的能力。\"}\n"
    "{\"id\":3,\"spelling\":\"absolute\",\"phonetic\":\"/ˈæbsəluːt/\",\"meaning\":\"adj. 绝对的；完全的\",\"example\":\"I have absolute confidence in her.\",\"example_cn\":\"我对她有绝对的信心。\"}\n"
    "{\"id\":4,\"spelling\":\"academic\",\"phonetic\":\"/ˌækəˈdemɪk/\",\"meaning\":\"adj. 学术的；学院的\",\"example\":\"The academic year starts in September.\",\"example_cn\":\"新学年从九月开始。\"}\n"
    "{\"id\":5,\"spelling\":\"accept\",\"phonetic\":\"/əkˈsept/\",\"meaning\":\"v. 接受；同意\",\"example\":\"She accepted the invitation warmly.\",\"example_cn\":\"她欣然接受了邀请。\"}\n"
    "{\"id\":6,\"spelling\":\"access\",\"phonetic\":\"/ˈækses/\",\"meaning\":\"n. 通道；访问  v. 访问\",\"example\":\"Students have free access to the library.\",\"example_cn\":\"学生可以免费使用图书馆。\"}\n"
    "{\"id\":7,\"spelling\":\"accompany\",\"phonetic\":\"/əˈkʌmpəni/\",\"meaning\":\"v. 陪伴；伴随\",\"example\":\"Thunder usually accompanies lightning.\",\"example_cn\":\"雷声通常伴随着闪电。\"}\n"
    "{\"id\":8,\"spelling\":\"achieve\",\"phonetic\":\"/əˈtʃiːv/\",\"meaning\":\"v. 达到；完成；实现\",\"example\":\"He achieved his goal in two years.\",\"example_cn\":\"他在两年内实现了目标。\"}\n"
    "{\"id\":9,\"spelling\":\"acquire\",\"phonetic\":\"/əˈkwaɪə(r)/\",\"meaning\":\"v. 获得；取得；学到\",\"example\":\"She acquired a good command of English.\",\"example_cn\":\"她掌握了扎实的英语能力。\"}\n"
    "{\"id\":10,\"spelling\":\"adapt\",\"phonetic\":\"/əˈdæpt/\",\"meaning\":\"v. 适应；改编\",\"example\":\"It takes time to adapt to a new city.\",\"example_cn\":\"适应一座新城市需要时间。\"}\n"
    "{\"id\":11,\"spelling\":\"adequate\",\"phonetic\":\"/ˈædɪkwət/\",\"meaning\":\"adj. 足够的；适当的\",\"example\":\"The room is adequate for two people.\",\"example_cn\":\"这间房够两个人住了。\"}\n"
    "{\"id\":12,\"spelling\":\"adjust\",\"phonetic\":\"/əˈdʒʌst/\",\"meaning\":\"v. 调整；适应\",\"example\":\"Please adjust the screen brightness.\",\"example_cn\":\"请调整屏幕亮度。\"}\n"
    "{\"id\":13,\"spelling\":\"admire\",\"phonetic\":\"/ədˈmaɪə(r)/\",\"meaning\":\"v. 钦佩；欣赏\",\"example\":\"I admire her patience and focus.\",\"example_cn\":\"我钦佩她的耐心与专注。\"}\n"
    "{\"id\":14,\"spelling\":\"adopt\",\"phonetic\":\"/əˈdɒpt/\",\"meaning\":\"v. 采用；收养\",\"example\":\"The team adopted a cleaner architecture.\",\"example_cn\":\"团队采用了一套更简洁的架构。\"}\n"
    "{\"id\":15,\"spelling\":\"advance\",\"phonetic\":\"/ədˈvɑːns/\",\"meaning\":\"n. 前进；进步  v. 推进\",\"example\":\"Medical science advances quickly.\",\"example_cn\":\"医学科学发展迅速。\"}\n"
    "{\"id\":16,\"spelling\":\"advantage\",\"phonetic\":\"/ədˈvɑːntɪdʒ/\",\"meaning\":\"n. 优势；有利条件\",\"example\":\"Speaking two languages is a clear advantage.\",\"example_cn\":\"会说双语是一项明显优势。\"}\n"
    "{\"id\":17,\"spelling\":\"affect\",\"phonetic\":\"/əˈfekt/\",\"meaning\":\"v. 影响；感动\",\"example\":\"Weather often affects our mood.\",\"example_cn\":\"天气经常影响我们的心情。\"}\n"
    "{\"id\":18,\"spelling\":\"afford\",\"phonetic\":\"/əˈfɔːd/\",\"meaning\":\"v. 买得起；负担得起\",\"example\":\"We cannot afford to waste time.\",\"example_cn\":\"我们浪费不起时间。\"}\n"
    "{\"id\":19,\"spelling\":\"aggressive\",\"phonetic\":\"/əˈɡresɪv/\",\"meaning\":\"adj. 积极进取的；好斗的\",\"example\":\"They set an aggressive release schedule.\",\"example_cn\":\"他们制定了激进的发布计划。\"}\n"
    "{\"id\":20,\"spelling\":\"alternative\",\"phonetic\":\"/ɔːlˈtɜːnətɪv/\",\"meaning\":\"n. 替代方案  adj. 可替代的\",\"example\":\"Is there an offline alternative to this API?\",\"example_cn\":\"这个接口有离线替代方案吗？\"}\n"
    "{\"id\":21,\"spelling\":\"ambiguous\",\"phonetic\":\"/æmˈbɪɡjuəs/\",\"meaning\":\"adj. 模棱两可的；含糊的\",\"example\":\"The requirement was slightly ambiguous.\",\"example_cn\":\"这项需求略显含糊。\"}\n"
    "{\"id\":22,\"spelling\":\"analyze\",\"phonetic\":\"/ˈænəlaɪz/\",\"meaning\":\"v. 分析；解析\",\"example\":\"Let us analyze the benchmark results.\",\"example_cn\":\"让我们来分析一下基准测试结果。\"}\n"
    "{\"id\":23,\"spelling\":\"apparent\",\"phonetic\":\"/əˈpærənt/\",\"meaning\":\"adj. 明显的；表面上的\",\"example\":\"It became apparent that caching helped.\",\"example_cn\":\"很明显缓存起到了作用。\"}\n"
    "{\"id\":24,\"spelling\":\"appreciate\",\"phonetic\":\"/əˈpriːʃieɪt/\",\"meaning\":\"v. 感激；欣赏；理解\",\"example\":\"I really appreciate your timely feedback.\",\"example_cn\":\"非常感谢你及时的反馈。\"}\n"
    "{\"id\":25,\"spelling\":\"approach\",\"phonetic\":\"/əˈprəʊtʃ/\",\"meaning\":\"n. 方法；途径  v. 接近\",\"example\":\"We chose a lightweight streaming approach.\",\"example_cn\":\"我们选择了轻量流式方案。\"}\n"
    "{\"id\":26,\"spelling\":\"appropriate\",\"phonetic\":\"/əˈprəʊpriət/\",\"meaning\":\"adj. 适当的；恰当的\",\"example\":\"Pick an appropriate review interval.\",\"example_cn\":\"选择一个合适的复习间隔。\"}\n"
    "{\"id\":27,\"spelling\":\"coherent\",\"phonetic\":\"/kəʊˈhɪərənt/\",\"meaning\":\"adj. 连贯的；条理清晰的\",\"example\":\"She gave a coherent explanation of the design.\",\"example_cn\":\"她对设计给出了条理清晰的解释。\"}\n"
    "{\"id\":28,\"spelling\":\"concise\",\"phonetic\":\"/kənˈsaɪs/\",\"meaning\":\"adj. 简明的；简洁的\",\"example\":\"Keep the interface concise and predictable.\",\"example_cn\":\"保持接口简洁且可预测。\"}\n"
    "{\"id\":29,\"spelling\":\"consistent\",\"phonetic\":\"/kənˈsɪstənt/\",\"meaning\":\"adj. 一致的；持续的\",\"example\":\"Consistent daily review builds long-term memory.\",\"example_cn\":\"每天坚持复习能建立长期记忆。\"}\n"
    "{\"id\":30,\"spelling\":\"efficient\",\"phonetic\":\"/ɪˈfɪʃnt/\",\"meaning\":\"adj. 高效的；有能力的\",\"example\":\"An offset index makes lookup very efficient.\",\"example_cn\":\"偏移索引让查询非常高效。\"}\n"
    "{\"id\":31,\"spelling\":\"resilient\",\"phonetic\":\"/rɪˈzɪliənt/\",\"meaning\":\"adj. 有韧性的；能迅速恢复的\",\"example\":\"Local storage makes the device resilient offline.\",\"example_cn\":\"本地存储让设备断网时依然稳定。\"}\n"
    "{\"id\":32,\"spelling\":\"ubiquitous\",\"phonetic\":\"/juːˈbɪkwɪtəs/\",\"meaning\":\"adj. 无处不在的；普遍存在的\",\"example\":\"Smartphones have become ubiquitous in daily life.\",\"example_cn\":\"智能手机在日常生活中已无处不在。\"}\n";
