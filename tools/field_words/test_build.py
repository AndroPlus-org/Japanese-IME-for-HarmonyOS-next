#!/usr/bin/env python3
"""タグの分け方 (build.py の place) と、新しいカテゴリの知らせ (report.py) の試験: python3 test_build.py"""
import json
import os
import tempfile
import unittest
from unittest import mock

import build
import report


def tag(slug, parent=None, words=1):
    return {'slug': slug, 'name': slug, 'parent': {'slug': parent, 'name': parent} if parent else None, 'word_count': words}


NOW = [tag(t, '人名' if t == 'vtuber' else None) for _, tags in build.FIELDS for t in tags] + [tag(t) for t in build.UNUSED]


class Place(unittest.TestCase):
    def put(self, *more):
        fields, new = build.place(NOW + list(more))
        base = dict(build.FIELDS)
        return {k: v[len(base[k]):] for k, v in fields.items() if len(v) > len(base[k])}, [x['slug'] for x in new]

    def test_now(self):
        self.assertEqual(self.put(), ({}, []))   # VTuber の親は人名だが、VTuber の分野のまま

    def test_child(self):
        self.assertEqual(self.put(tag('病名・症状', '医学'), tag('感染症', '病名・症状'), tag('声優', '人名')), ({'med': ['病名・症状', '感染症'], 'person': ['声優']}, []))

    def test_unused_child(self):
        self.assertEqual(self.put(tag('海外の地名', '地名')), ({}, []))

    def test_new(self):
        self.assertEqual(self.put(tag('料理'), tag('和食', '料理'), tag('輪1', '輪2'), tag('輪2', '輪1')), ({}, ['料理', '和食', '輪1', '輪2']))

    def test_gone(self):
        with self.assertRaises(SystemExit):
            build.place([x for x in NOW if x['slug'] != '歴史'])


class Report(unittest.TestCase):
    def run_main(self, tags, told):
        sent = []

        def gh(*args, data=None):
            if data is None:
                return [{'body': None}, {'body': told}]
            sent.append(json.loads(data))
            return {'html_url': 'x'}
        with tempfile.TemporaryDirectory() as d, mock.patch.object(report, 'gh', gh), mock.patch.dict(os.environ, {'GITHUB_REPOSITORY': 'a/b'}), mock.patch('sys.argv', ['', d]):
            with open(os.path.join(d, '_new_tags.json'), 'w', encoding='utf-8') as f:
                json.dump(tags, f)
            report.main()
        return sent

    def test_once(self):
        food, sky = {'slug': '料理', 'name': '料理', 'words': 1200}, {'slug': '天文', 'name': '天文', 'words': 30}
        first = self.run_main([food], '')
        self.assertIn('料理', first[0]['title'])
        self.assertIn('1,200 語', first[0]['body'])
        self.assertEqual(self.run_main([food], first[0]['body']), [])
        second = self.run_main([food, sky], first[0]['body'])
        self.assertIn('天文', second[0]['body'])
        self.assertNotIn('料理', second[0]['body'])

    def test_empty(self):
        self.assertEqual(self.run_main([{'slug': '空', 'name': '空', 'words': 0}], ''), [])

    def test_name(self):
        body = self.run_main([{'slug': 'x-->`', 'name': '`\n# @someone`', 'words': 1}], '')[0]['body']
        self.assertIn('- `# @someone` (1 語) <!-- verbivium-tag: x--%3E%60 -->', body)


if __name__ == '__main__':
    unittest.main()
