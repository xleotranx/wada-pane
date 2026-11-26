#include "snap_i18n.h"
#include "wada_i18n.h"

static const wada_i18n_pair k_snap_strings[] = {
    {"Wada Snap", "Wada Snap"},
    {"Pause Snapping", "Tạm dừng gắn cửa sổ"},
    {"Resume Snapping", "Tiếp tục gắn cửa sổ"},
    {"Settings…", "Cài đặt…"},
    {"Undo Last Snap", "Hoàn tác lần gắn trước"},
    {"Quit Wada Snap", "Thoát Wada Snap"},

    /* Tabs / sections */
    {"General", "Chung"},

    /* Permissions */
    {"Not Granted", "Chưa cấp quyền"},
    {"Open System Settings", "Mở Cài đặt Hệ thống"},
    {"Paused", "Đang tạm dừng"},

    /* Layout editor */
    {"Fill", "Đầy màn hình"},
    {"Split", "Chia đôi"},
    {"Built-in", "Mặc định"},
    {"New Layout", "Bố cục mới"},
    {"Duplicate", "Nhân bản"},
    {"Delete", "Xóa"},
    {"Layout Name", "Tên bố cục"},
    {"No free space left on 12×12 grid", "Không còn ô trống trên lưới 12×12"},
    {"%d zone", "%d vùng"},
    {"%d zones", "%d vùng"},
    {"Already in this stack", "Đã có trong ngăn này"},
    {"Halves", "Chia 2"},
    {"Thirds", "Chia 3"},
    {"Main + Side", "Chính + Phụ"},
    {"Quarters", "Chia 4"},

    /* General / Transfer */
    {"Language", "Ngôn ngữ"},
    {"Launch at Login", "Khởi chạy khi đăng nhập"},
    {"Pending Approval", "Chờ phê duyệt"},
    {"Import Config…", "Nhập cấu hình…"},
    {"Export Config…", "Xuất cấu hình…"},
    {"Import Wada Snap Configuration?", "Nhập cấu hình Wada Snap?"},
    {"Replace saved layouts and tray with %s?", "Thay thế các bố cục và khay đã lưu bằng %s?"},
    {"Import", "Nhập"},
    {"Cancel", "Hủy"},
    {"Exported configuration.", "Đã xuất cấu hình."},
    {"Imported configuration.", "Đã nhập cấu hình."},
    {"No previous snap to undo.", "Không có thao tác gắn nào để hoàn tác."},
    {"Restored window to pre-snap position.", "Đã khôi phục cửa sổ về vị trí trước khi gắn."},
    {"Could not undo last snap (window closed or unavailable).", "Không thể hoàn tác (cửa sổ đã đóng hoặc không khả dụng)."},
    {"Moved window to next display.", "Đã chuyển cửa sổ sang màn hình tiếp theo."},
    {"Need at least two displays to move window.", "Cần ít nhất hai màn hình để chuyển cửa sổ."},
    {"Window could only be partly arranged (clamped by app).", "Cửa sổ chỉ có thể sắp xếp một phần (giới hạn bởi ứng dụng)."},
    {"Window arrangement failed and could not be fully restored.", "Sắp xếp cửa sổ thất bại và không thể khôi phục hoàn toàn."},

    /* Two-pane settings */
    {"Settings", "Cài đặt"},
    {"Snapping", "Gắn cửa sổ"},
    {"In your tray", "Trong khay của bạn"},
    {"Start from", "Bắt đầu từ"},
    {"Full", "Toàn màn hình"},
    {"Custom Layout", "Bố cục tùy chỉnh"},
    {"Remove from tray", "Gỡ khỏi khay"},
    {"Your tray is empty", "Khay của bạn đang trống"},
    {"Add a layout and it appears while you drag a window.", "Thêm bố cục để nó xuất hiện khi bạn kéo cửa sổ."},
    {"Drag a zone to move it, drag its edge to resize, drag empty space to add one.", "Kéo vùng để di chuyển, kéo cạnh để đổi cỡ, kéo ô trống để thêm vùng."},
    {"Delete zone", "Xóa vùng"},
    {"Built-in layouts can't be changed. Duplicate one to make it yours.", "Bố cục mặc định không thể sửa. Nhân bản để tạo bản của bạn."},
    {"Add layout…", "Thêm bố cục…"},
    {"Add back to the tray", "Thêm lại vào khay"},
    {"Add zone", "Thêm vùng"},
    {"Back to", "Quay lại"},
    {"Selected zone", "Vùng đang chọn"},
    {"of", "trên"},
    {"Add layout", "Thêm bố cục"},
    {"%s  ·  %d zone", "%s  ·  %d vùng"},
    {"%s  ·  %d zones", "%s  ·  %d vùng"},
    {"Drag a window toward the edge of the screen. The tray appears and you drop the window on a layout.", "Kéo cửa sổ về mép màn hình. Khay bố cục hiện ra và bạn thả cửa sổ vào một bố cục."},
    {"Wada Snap needs Accessibility to arrange windows.", "Wada Snap cần quyền Trợ năng để sắp xếp cửa sổ."},
    {"Wada Snap needs Input Monitoring to see window drags.", "Wada Snap cần quyền Giám sát nhập liệu để nhận diện thao tác kéo."},
    {"Edit", "Sửa"},
    {"Keyboard Shortcuts", "Phím tắt"},
    {"Center", "Căn giữa"},
    {"Next Display", "Màn hình tiếp theo"},
    {"Undo", "Hoàn tác"},
};

wada_status snap_i18n_register(wada_scope *owner) {
    wada_i18n_init();
    return wada_i18n_register(owner, k_snap_strings,
                              (int)(sizeof(k_snap_strings) / sizeof(k_snap_strings[0])));
}
