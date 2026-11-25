#include "snap_i18n.h"
#include "wada_i18n.h"

static const wada_i18n_pair k_snap_strings[] = {
    {"Wada Snap", "Wada Snap"},
    {"Pause Snapping", "Tạm dừng gắn cửa sổ"},
    {"Resume Snapping", "Tiếp tục gắn cửa sổ"},
    {"Settings…", "Cài đặt…"},
    {"Save Window Group…", "Lưu nhóm cửa sổ…"},
    {"Restore Window Group", "Khôi phục nhóm cửa sổ"},
    {"No Saved Groups", "Chưa có nhóm đã lưu"},
    {"Permissions…", "Quyền truy cập…"},
    {"Snap Focused Window (Fill)", "Gắn cửa sổ đang chọn (Đầy màn hình)"},
    {"Snap Focused Window (Left Half)", "Gắn cửa sổ đang chọn (Nửa trái)"},
    {"Snap Focused Window (Right Half)", "Gắn cửa sổ đang chọn (Nửa phải)"},
    {"Quit Wada Snap", "Thoát Wada Snap"},

    /* Tabs / sections */
    {"Layouts", "Bố cục"},
    {"Tray", "Khay bố cục"},
    {"Window Groups", "Nhóm cửa sổ"},
    {"General", "Chung"},

    /* Permissions */
    {"Accessibility Permission", "Quyền Trợ năng"},
    {"Granted", "Đã cấp quyền"},
    {"Not Granted", "Chưa cấp quyền"},
    {"Request Accessibility Access", "Yêu cầu quyền Trợ năng"},
    {"Open System Settings", "Mở Cài đặt Hệ thống"},
    {"Recheck Permissions", "Kiểm tra lại quyền"},
    {"Event Monitor", "Giám sát sự kiện"},
    {"Active", "Đang hoạt động"},
    {"Paused", "Đang tạm dừng"},
    {"Unavailable (check Accessibility / Input Monitoring)", "Không khả dụng (kiểm tra Trợ năng / Giám sát nhập liệu)"},

    /* Layout editor */
    {"Fill", "Đầy màn hình"},
    {"Split", "Chia đôi"},
    {"Built-in", "Mặc định"},
    {"Custom", "Tùy chỉnh"},
    {"New Layout", "Bố cục mới"},
    {"Duplicate", "Nhân bản"},
    {"Delete", "Xóa"},
    {"Rename", "Đổi tên"},
    {"Layout Name", "Tên bố cục"},
    {"Add Zone", "Thêm vùng"},
    {"Delete Zone", "Xóa vùng"},
    {"Selected Zone", "Vùng đang chọn"},
    {"Invalid zone placement (overlaps or out of 12×12 grid)", "Vị trí vùng không hợp lệ (trùng lặp hoặc ngoài lưới 12×12)"},
    {"Built-in layouts are read-only. Duplicate to customize.", "Bố cục mặc định chỉ đọc. Nhân bản để tùy chỉnh."},
    {"Drag zone to move • Drag edges/corners to resize • Drag empty grid to create", "Kéo vùng để di chuyển • Kéo cạnh/góc để đổi kích thước • Kéo ô trống để tạo vùng"},
    {"Dragging a built-in layout automatically creates an editable copy.", "Kéo trên bố cục mặc định sẽ tự động tạo bản sao có thể chỉnh sửa."},
    {"Add to Tray", "Thêm vào khay"},
    {"In Tray", "Đang ở khay"},
    {"Remove from Tray", "Gỡ khỏi khay"},
    {"Quick Templates:", "Mẫu nhanh:"},
    {"Halves", "Chia 2"},
    {"Thirds", "Chia 3"},
    {"Main + Side", "Chính + Phụ"},
    {"Quarters", "Chia 4"},
    {"Tray Stacks", "Các ngăn khay"},
    {"Remove", "Xóa"},
    {"Permissions & Monitoring", "Quyền & Giám sát"},
    {"Appearance & System", "Giao diện & Hệ thống"},
    {"Backup & Transfer", "Sao lưu & Chuyển cấu hình"},

    /* Tray settings */
    {"Tray Placement", "Vị trí khay"},
    {"Vertical Position", "Vị trí dọc"},
    {"Window Gap (px)", "Khoảng cách cửa sổ (px)"},
    {"Stack Dwell (ms)", "Độ trễ chuyển lớp (ms)"},
    {"Visible Stacks", "Số ngăn hiển thị"},
    {"Preview Tray on Desktop", "Xem trước khay trên màn hình"},
    {"Move Up", "Lên trên"},
    {"Move Down", "Xuống dưới"},
    {"Add Stack", "Thêm ngăn"},

    /* Groups */
    {"Capture Current Windows", "Lưu các cửa sổ hiện tại"},
    {"Group Name", "Tên nhóm"},
    {"Restore", "Khôi phục"},
    {"Captured %d windows (%d skipped)", "Đã lưu %d cửa sổ (bỏ qua %d)"},
    {"Restored %d, skipped %d, failed %d", "Đã khôi phục %d, bỏ qua %d, lỗi %d"},

    /* General / Transfer */
    {"Language", "Ngôn ngữ"},
    {"Theme", "Giao diện"},
    {"Dark", "Tối"},
    {"Light", "Sáng"},
    {"Launch at Login", "Khởi chạy khi đăng nhập"},
    {"Enabled", "Đã bật"},
    {"Pending Approval", "Chờ phê duyệt"},
    {"Disabled", "Đã tắt"},
    {"Import Config…", "Nhập cấu hình…"},
    {"Export Config…", "Xuất cấu hình…"},
    {"Storage Status", "Trạng thái lưu trữ"},
    {"Window could only be partly arranged (clamped by app).", "Cửa sổ chỉ có thể sắp xếp một phần (giới hạn bởi ứng dụng)."},
    {"Window arrangement failed and could not be fully restored.", "Sắp xếp cửa sổ thất bại và không thể khôi phục hoàn toàn."}
};

wada_status snap_i18n_register(wada_scope *owner) {
    wada_i18n_init();
    return wada_i18n_register(owner, k_snap_strings,
                              (int)(sizeof(k_snap_strings) / sizeof(k_snap_strings[0])));
}
