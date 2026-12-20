// The custom decoration on macOS. The window keeps its title bar style, so AppKit still gives it rounded corners,
// the shadow, edge resizing, the traffic lights, Spaces and native fullscreen; the content view is stretched under a
// transparent, untitled title bar so the application draws the whole window. A transparent view over GLFW's content
// view claims the points the application's layout calls caption or button, starts AppKit's own window drag from a
// press on the caption, and lets every other point fall through to GLFW. Built without ARC, like GLFW.
#import <Cocoa/Cocoa.h>

#include "WindowChrome.h"
#include "components/window/Window.h"

#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

namespace vke {
  class CocoaWindowChrome;
}

@interface VkeTitleBarView : NSView {
  vke::CocoaWindowChrome* chrome;
}
- (instancetype)initWithFrame:(NSRect)frame chrome:(vke::CocoaWindowChrome*)owner;
- (void)detachChrome;
@end

namespace vke {

  class CocoaWindowChrome final : public WindowChrome {
  public:
    CocoaWindowChrome(Window& owner,
                      GLFWwindow* window,
                      const bool showSystemControls)
      : WindowChrome(owner, window), m_showSystemControls(showSystemControls)
    {
      m_nsWindow = (NSWindow*) glfwGetCocoaWindow(window);
      NSView* content = (NSView*) glfwGetCocoaView(window);

      // The content view grows over the title bar; the content size is put back so the window keeps the size asked
      // for, now all of it the application's.
      const NSSize contentSize = [content frame].size;
      [m_nsWindow setStyleMask:[m_nsWindow styleMask] | NSWindowStyleMaskFullSizeContentView];
      [m_nsWindow setTitlebarAppearsTransparent:YES];
      [m_nsWindow setTitleVisibility:NSWindowTitleHidden];
      [m_nsWindow setContentSize:contentSize];

      hideSystemControls();

      m_view = [[VkeTitleBarView alloc] initWithFrame:[content bounds] chrome:this];
      [m_view setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
      [content addSubview:m_view];
    }

    ~CocoaWindowChrome() override
    {
      [m_view detachChrome];
      [m_view removeFromSuperview];
      [m_view release];
    }

    CocoaWindowChrome(const CocoaWindowChrome&) = delete;
    CocoaWindowChrome& operator=(const CocoaWindowChrome&) = delete;

    void update() override
    {
      // Outside GLFW's event polling, so objects AppKit autoreleases here need a pool of their own.
      @autoreleasepool
      {
        // A style mask change (leaving fullscreen) can bring the buttons back.
        hideSystemControls();

        m_hovered.reset();

        const NSPoint inWindow = [m_nsWindow mouseLocationOutsideOfEventStream];
        const NSPoint point = [m_view convertPoint:inWindow fromView:nil];
        if (NSPointInRect(point, [m_view bounds]))
        {
          m_hovered = controlForHit(hitTestView(point));
        }
      }
    }

    [[nodiscard]] TitleBarCapabilities getCapabilities() const override
    {
      @autoreleasepool
      {
        return readCapabilities();
      }
    }

    [[nodiscard]] TitleBarCapabilities readCapabilities() const
    {
      TitleBarCapabilities capabilities;
      capabilities.customTitleBar = true;
      capabilities.systemControls = m_showSystemControls;

      if (m_showSystemControls && !isNativeFullscreen())
      {
        NSRect area = NSZeroRect;
        for (const NSWindowButton kind : { NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton })
        {
          if (NSButton* button = [m_nsWindow standardWindowButton:kind]; button != nil)
          {
            area = NSUnionRect(area, [button convertRect:[button bounds] toView:m_view]);
          }
        }

        capabilities.systemControlsArea = {
          .x = static_cast<float>(NSMinX(area)),
          .y = static_cast<float>(NSMinY(area)),
          .width = static_cast<float>(NSWidth(area)),
          .height = static_cast<float>(NSHeight(area))
        };
      }

      return capabilities;
    }

    [[nodiscard]] bool isNativeFullscreen() const
    {
      return ([m_nsWindow styleMask] & NSWindowStyleMaskFullScreen) != 0;
    }

    // The view is flipped, so its points are window content coordinates as GLFW reports them.
    [[nodiscard]] WindowHit hitTestView(const NSPoint point) const
    {
      if (isNativeFullscreen())
      {
        return WindowHit::client;
      }

      return hitTest(static_cast<float>(point.x), static_cast<float>(point.y));
    }

    void mouseDown(NSEvent* event)
    {
      const WindowHit hit = hitTestView([m_view convertPoint:[event locationInWindow] fromView:nil]);

      if (controlForHit(hit))
      {
        m_buttons.press(hit);
        return;
      }

      m_buttons.cancel();

      if (hit != WindowHit::caption)
      {
        return;
      }

      if ([event clickCount] >= 2)
      {
        doubleClickCaption();
        return;
      }

      [m_nsWindow performWindowDragWithEvent:event];
    }

    void mouseUp(NSEvent* event)
    {
      const WindowHit hit = hitTestView([m_view convertPoint:[event locationInWindow] fromView:nil]);

      if (const auto clicked = m_buttons.release(hit))
      {
        activate(*clicked);
      }
    }

  private:
    NSWindow* m_nsWindow = nil;
    VkeTitleBarView* m_view = nil;
    bool m_showSystemControls;

    void hideSystemControls() const
    {
      if (m_showSystemControls)
      {
        return;
      }

      for (const NSWindowButton kind : { NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton })
      {
        [[m_nsWindow standardWindowButton:kind] setHidden:YES];
      }
    }

    // What the user chose in Desktop & Dock for a double click on a title bar: zoom, minimize or nothing.
    void doubleClickCaption() const
    {
      NSUserDefaults* defaults = [NSUserDefaults standardUserDefaults];
      NSString* action = [defaults stringForKey:@"AppleActionOnDoubleClick"];

      if (action == nil)
      {
        // Before macOS 10.11 the setting was a minimize flag.
        if ([defaults boolForKey:@"AppleMiniaturizeOnDoubleClick"])
        {
          [m_nsWindow miniaturize:nil];
        }
        else
        {
          [m_nsWindow zoom:nil];
        }
        return;
      }

      if ([action isEqualToString:@"Minimize"])
      {
        [m_nsWindow miniaturize:nil];
      }
      else if (![action isEqualToString:@"None"])
      {
        [m_nsWindow zoom:nil];
      }
    }
  };

  std::unique_ptr<WindowChrome> createCocoaWindowChrome(Window& owner,
                                                        GLFWwindow* window,
                                                        const bool showSystemControls)
  {
    return std::make_unique<CocoaWindowChrome>(owner, window, showSystemControls);
  }

} // namespace vke

@implementation VkeTitleBarView

- (instancetype)initWithFrame:(NSRect)frame chrome:(vke::CocoaWindowChrome*)owner
{
  self = [super initWithFrame:frame];
  if (self != nil)
  {
    chrome = owner;
  }
  return self;
}

- (void)detachChrome
{
  chrome = nullptr;
}

- (BOOL)isFlipped
{
  return YES;
}

- (BOOL)acceptsFirstMouse:(NSEvent*)event
{
  return YES;
}

- (BOOL)mouseDownCanMoveWindow
{
  return NO;
}

// Only the caption and the buttons are this view's; every other point goes to GLFW's view underneath.
- (NSView*)hitTest:(NSPoint)point
{
  if (chrome == nullptr)
  {
    return nil;
  }

  const NSPoint local = [self convertPoint:point fromView:[self superview]];
  if (!NSPointInRect(local, [self bounds]))
  {
    return nil;
  }

  const vke::WindowHit hit = chrome->hitTestView(local);
  return (hit == vke::WindowHit::caption || vke::controlForHit(hit)) ? self : nil;
}

- (void)mouseDown:(NSEvent*)event
{
  if (chrome != nullptr)
  {
    chrome->mouseDown(event);
  }
}

- (void)mouseUp:(NSEvent*)event
{
  if (chrome != nullptr)
  {
    chrome->mouseUp(event);
  }
}

@end
