#ifndef SRC_UI_UI_THEME_H_
#define SRC_UI_UI_THEME_H_

#include <QtGui/QColor>

class QApplication;
class QWidget;

namespace UiTheme {
enum class ControlRole { kSecondary, kPrimary, kDanger, kText };
enum class TextRole { kBody, kPageTitle, kSectionTitle, kSecondary, kCaption };
enum class FeedbackState { kNone, kSuccess, kWarning, kError, kStale };
enum class SurfaceRole { kDefault, kAlternate };
enum class ColorRole {
    kMapBackground,
    kMapStudyAreaOutline,
    kMapStudyAreaFill,
    kMapSamplePendingOutline,
    kMapSampleAcceptedOutline,
    kMapSampleAcceptedFill,
    kMapSampleRejectedOutline,
    kMapSampleRejectedFill,
    kMapSampleUncertainOutline,
    kMapSampleUncertainFill,
    kMapSelection,
};

/**
 * @brief Applies requested state after validating all required invariants.
 */
void Apply(QApplication* application);
/**
 * @brief Updates control role and its dependent state.
 */
void SetControlRole(QWidget* widget, ControlRole role);
/**
 * @brief Updates text role and its dependent state.
 */
void SetTextRole(QWidget* widget, TextRole role);
/**
 * @brief Updates feedback state and its dependent state.
 */
void SetFeedbackState(QWidget* widget, FeedbackState state);
/**
 * @brief Updates surface role and its dependent state.
 */
void SetSurfaceRole(QWidget* widget, SurfaceRole role);
/**
 * @brief Updates semantic property and its dependent state.
 */
void SetSemanticProperty(QWidget* widget, const char* property_name,
                         const char* property_value);
/**
 * @brief Returns the palette color assigned to the requested semantic role.
 */
QColor Color(ColorRole role);
}  // namespace UiTheme

#endif  // SRC_UI_UI_THEME_H_
