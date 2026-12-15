import 'dart:convert';

import 'package:shared_preferences/shared_preferences.dart';

import '../models/device_models.dart';

class WordOfflineStore {
  WordOfflineStore(this._prefs);

  static const _kTodayCache = 'th_word_today_cache_v1';
  static const _kPending = 'th_word_pending_reviews_v1';

  final SharedPreferences? _prefs;

  List<WordItem> loadTodayCache() {
    final raw = _prefs?.getString(_kTodayCache);
    if (raw == null || raw.isEmpty) return const [];
    try {
      final decoded = jsonDecode(raw);
      if (decoded is Map<String, dynamic> && decoded['items'] is List) {
        return (decoded['items'] as List)
            .whereType<Map<String, dynamic>>()
            .map(WordItem.fromJson)
            .toList();
      }
    } catch (_) {}
    return const [];
  }

  Future<void> saveTodayCache({
    required String book,
    required String bookTitle,
    required List<WordItem> items,
  }) async {
    await _prefs?.setString(
      _kTodayCache,
      jsonEncode({
        'book': book,
        'bookTitle': bookTitle,
        'cachedAt': DateTime.now().millisecondsSinceEpoch,
        'items': items.map((e) => e.toJson()).toList(),
      }),
    );
  }

  List<Map<String, dynamic>> loadPendingReviews() {
    final raw = _prefs?.getString(_kPending);
    if (raw == null || raw.isEmpty) return const [];
    try {
      final decoded = jsonDecode(raw);
      if (decoded is List) {
        return decoded.whereType<Map<String, dynamic>>().toList();
      }
    } catch (_) {}
    return const [];
  }

  Future<List<Map<String, dynamic>>> enqueueReview(
    String spelling,
    String result,
  ) async {
    final list = List<Map<String, dynamic>>.from(loadPendingReviews())
      ..add({
        'spelling': spelling,
        'result': result,
        'at': DateTime.now().millisecondsSinceEpoch ~/ 1000,
      });
    await _prefs?.setString(_kPending, jsonEncode(list));
    return list;
  }

  Future<void> clearPendingReviews() async {
    await _prefs?.remove(_kPending);
  }
}
