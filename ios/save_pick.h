// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
// 存档管理「选择备份并检查…」选中一项之后怎么走（纯函数，不碰 UIKit；单测 tests/save_pick_test.sh）。
// #2216：选择框要收文件夹（#2070），收文件夹时没点中任何文件「打开」也是亮的，点了就选中当前整个文件夹；
//   选到 S2Arm 自己的文档目录时，原先临时副本的目标在它里面，等于把目录拷进自己（错误 514），玩家只看到一句读不了。
#pragma once
#import <Foundation/Foundation.h>
#include <stdlib.h>

enum s2a_save_pick {
    S2A_SAVE_PICK_ONE,      // 正好一份 .s2asave（选中的就是文件也算）：直接检查
    S2A_SAVE_PICK_MANY,     // 几份：列出来让玩家点
    S2A_SAVE_PICK_FOLDER,   // 没有 .s2asave：当其他工具的存档文件夹，整个交给服务层认（#2070，照旧）
    S2A_SAVE_PICK_NONE,     // 没有 .s2asave，又包住 S2Arm 自己的目录：不拷，说明白里面没有
};
// 临时副本放 Caches：不在文档目录里，选到文档目录也不会拷进自己；App 没来得及清的由系统回收
static inline NSString *s2a_save_import_dir(void) {
    return [NSSearchPathForDirectoriesInDomains(NSCachesDirectory, NSUserDomainMask, YES).firstObject stringByAppendingPathComponent:@"s2a-save-imports"];
}
static inline NSString *s2a_save_pick_real(NSString *path) {   // /var 是 /private/var 的链接，两边都解开再比
    char *r = path.length ? realpath(path.fileSystemRepresentation, NULL) : NULL;
    NSString *s = r ? [NSFileManager.defaultManager stringWithFileSystemRepresentation:r length:strlen(r)] : path;
    free(r); return s;
}
static inline BOOL s2a_save_pick_wraps(NSString *folder, NSString *inner) {
    NSString *f = s2a_save_pick_real(folder), *i = s2a_save_pick_real(inner);
    if (!f.length || !i.length) return NO;
    return [i isEqualToString:f] || [i hasPrefix:[f hasSuffix:@"/"] ? f : [f stringByAppendingString:@"/"]];
}
// 这一层与一层子目录里的 .s2asave，新的在前（同一时刻按路径）；隐藏项与链接不看
static inline NSArray<NSURL *> *s2a_save_pick_backups(NSURL *folder) {
    NSArray *keys = @[NSURLIsDirectoryKey, NSURLIsSymbolicLinkKey, NSURLContentModificationDateKey];
    NSMutableArray<NSURL *> *out = [NSMutableArray new], *dirs = [NSMutableArray arrayWithObject:folder];
    for (NSUInteger n = 0, top = 1; n < dirs.count; n++) {
        for (NSURL *u in [NSFileManager.defaultManager contentsOfDirectoryAtURL:dirs[n] includingPropertiesForKeys:keys options:NSDirectoryEnumerationSkipsHiddenFiles error:nil]) {
            NSNumber *dir = nil, *link = nil; [u getResourceValue:&dir forKey:NSURLIsDirectoryKey error:nil]; [u getResourceValue:&link forKey:NSURLIsSymbolicLinkKey error:nil];
            if (link.boolValue) continue;
            if (!dir.boolValue) { if ([u.pathExtension.lowercaseString isEqualToString:@"s2asave"]) [out addObject:u]; }
            else if (n < top) [dirs addObject:u];
        }
    }
    [out sortUsingComparator:^NSComparisonResult(NSURL *a, NSURL *b) {
        NSDate *x = nil, *y = nil; [a getResourceValue:&x forKey:NSURLContentModificationDateKey error:nil]; [b getResourceValue:&y forKey:NSURLContentModificationDateKey error:nil];
        NSComparisonResult r = [y ?: NSDate.distantPast compare:x ?: NSDate.distantPast];
        return r != NSOrderedSame ? r : [a.path compare:b.path];
    }];
    return out;
}
// own = S2Arm 自己的目录（文档目录、存档事务目录、临时副本目录）：选中的文件夹包住其中任何一个就不整个拷
static inline enum s2a_save_pick s2a_save_pick_plan(NSURL *picked, NSArray<NSString *> *own, NSArray<NSURL *> **found) {
    NSNumber *dir = nil; [picked getResourceValue:&dir forKey:NSURLIsDirectoryKey error:nil];
    if (!dir.boolValue) { *found = @[picked]; return S2A_SAVE_PICK_ONE; }
    *found = s2a_save_pick_backups(picked);
    if ((*found).count) return (*found).count == 1 ? S2A_SAVE_PICK_ONE : S2A_SAVE_PICK_MANY;
    for (NSString *o in own) if (s2a_save_pick_wraps(picked.path, o)) return S2A_SAVE_PICK_NONE;
    return S2A_SAVE_PICK_FOLDER;
}
